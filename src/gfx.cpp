#include "gfx.h"

#include <dwmapi.h>
#include <wincodec.h>

#ifndef WDA_EXCLUDEFROMCAPTURE
#define WDA_EXCLUDEFROMCAPTURE 0x00000011
#endif

namespace {
const UINT_PTR kCloseTimer = 0xC105E;
const UINT_PTR kReleaseTimer = 0xC105F;
const UINT kReleaseAfterMs = 15000; // a window hidden this long gives its buffers back
// Logs which graphics step failed, with its error code, so a start-up failure can be diagnosed.
bool Fail(const wchar_t* step, HRESULT hr) {
    mc::Log(L"Graphics: %ls failed (0x%08lX)", step, static_cast<unsigned long>(hr));
    return false;
}
}

// ---------------------------------------------------------------------------------------------
// Gfx

Gfx& Gfx::Get() {
    static Gfx g;
    return g;
}

bool Gfx::Init() {
    if (!factory_) {
        D2D1_FACTORY_OPTIONS opts = {};
        const HRESULT hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &opts,
                                             reinterpret_cast<void**>(factory_.GetAddressOf()));
        if (FAILED(hr)) return Fail(L"Direct2D factory", hr);
    }
    if (!dwrite_) {
        const HRESULT hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                               reinterpret_cast<IUnknown**>(dwrite_.GetAddressOf()));
        if (FAILED(hr)) return Fail(L"DirectWrite factory", hr);
    }
    return CreateDevice();
}

bool Gfx::CreateDevice() {
    ReleaseDevice();
    HRESULT hr = CreateDXGIFactory1(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(dxgiFactory_.GetAddressOf()));
    if (FAILED(hr)) return Fail(L"DXGI factory", hr);

    // Prefer the GPU that drives the main screen, so the live glass capture can share textures with it.
    HMONITOR primary = mc::HomeMonitor(); // the screen MacClone lives on
    for (UINT i = 0;; ++i) {
        ComPtr<IDXGIAdapter1> a;
        if (dxgiFactory_->EnumAdapters1(i, &a) == DXGI_ERROR_NOT_FOUND) break;
        bool owns = false;
        for (UINT j = 0;; ++j) {
            ComPtr<IDXGIOutput> o;
            if (a->EnumOutputs(j, &o) == DXGI_ERROR_NOT_FOUND) break;
            DXGI_OUTPUT_DESC d = {};
            if (SUCCEEDED(o->GetDesc(&d)) && d.Monitor == primary) owns = true;
        }
        if (owns) {
            adapter_ = a;
            break;
        }
    }

    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1,
                                        D3D_FEATURE_LEVEL_10_0, D3D_FEATURE_LEVEL_9_3};
    const UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    hr = E_FAIL;
    if (adapter_)
        hr = D3D11CreateDevice(adapter_.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, flags, levels,
                               static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION, &d3d_, nullptr, nullptr);
    if (FAILED(hr)) {
        adapter_.Reset();
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, levels,
                               static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION, &d3d_, nullptr, nullptr);
    }
    if (FAILED(hr))
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, levels,
                               static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION, &d3d_, nullptr, nullptr);
    if (FAILED(hr)) return Fail(L"Direct3D 11 device", hr);
    if (FAILED(hr = d3d_.As(&dxgiDevice_))) return Fail(L"DXGI device", hr);
    if (!adapter_) {
        ComPtr<IDXGIAdapter> a;
        if (SUCCEEDED(dxgiDevice_->GetAdapter(&a))) a.As(&adapter_);
    }
    if (FAILED(hr = factory_->CreateDevice(dxgiDevice_.Get(), &d2dDevice_))) return Fail(L"Direct2D device", hr);
    if (FAILED(hr = d2dDevice_->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &dc_)))
        return Fail(L"Direct2D context", hr);
    dc_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    dc_->SetDpi(96.0f, 96.0f);
    layered_ = forceLayered_;
    if (!layered_ && FAILED(hr = DCompositionCreateDevice(dxgiDevice_.Get(), __uuidof(IDCompositionDevice),
                                                          reinterpret_cast<void**>(dcomp_.GetAddressOf())))) {
        Fail(L"DirectComposition device", hr);
        mc::Log(L"Graphics: using the layered-window fallback");
        layered_ = true;
    }
    ++generation_;
    lost_ = false;
    return true;
}

void Gfx::ReleaseDevice() {
    brush_.Reset();
    if (dc_) dc_->SetTarget(nullptr);
    dc_.Reset();
    d2dDevice_.Reset();
    dcomp_.Reset();
    dxgiDevice_.Reset();
    d3d_.Reset();
    adapter_.Reset();
    dxgiFactory_.Reset();
}

bool Gfx::Recover() {
    mc::Log(L"Graphics device lost; recreating");
    for (Surface* s : surfaces_) s->ReleaseGraphics();
    if (!CreateDevice()) return false;
    for (Surface* s : surfaces_) {
        s->CreateGraphics();
        s->Invalidate();
    }
    return true;
}

ComPtr<ID2D1Bitmap1> Gfx::MakeBitmap(const IconPixels& icon) {
    ComPtr<ID2D1Bitmap1> bmp;
    if (!dc_ || icon.Empty()) return bmp;
    D2D1_BITMAP_PROPERTIES1 props = {};
    props.pixelFormat = {DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED};
    props.dpiX = 96.0f;
    props.dpiY = 96.0f;
    dc_->CreateBitmap(D2D1::SizeU(icon.w, icon.h), icon.px.data(), icon.w * 4, &props, &bmp);
    return bmp;
}

ComPtr<ID2D1Bitmap1> Gfx::MakeTarget(UINT w, UINT h) {
    ComPtr<ID2D1Bitmap1> bmp;
    if (!dc_) return bmp;
    D2D1_BITMAP_PROPERTIES1 props = {};
    props.pixelFormat = {DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED};
    props.dpiX = 96.0f;
    props.dpiY = 96.0f;
    props.bitmapOptions = D2D1_BITMAP_OPTIONS_TARGET;
    dc_->CreateBitmap(D2D1::SizeU(std::max(1u, w), std::max(1u, h)), nullptr, 0, &props, &bmp);
    return bmp;
}

ID2D1SolidColorBrush* Gfx::Brush(const D2D1_COLOR_F& c) {
    if (!brush_ && dc_) dc_->CreateSolidColorBrush(c, &brush_);
    if (brush_) brush_->SetColor(c);
    return brush_.Get();
}

void Gfx::Commit() {
    if (dcomp_) dcomp_->Commit();
}

bool Gfx::IsWine() {
    static const bool wine = GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version") != nullptr;
    return wine;
}

HANDLE Gfx::FrameTimer() {
    if (!frameTimer_) {
        // A periodic auto-reset timer. Nothing waits on it while MacClone is idle, so it wakes nobody then.
        frameTimer_ = CreateWaitableTimerExW(nullptr, nullptr, 0x00000002 /*HIGH_RESOLUTION*/, TIMER_ALL_ACCESS);
        if (!frameTimer_) frameTimer_ = CreateWaitableTimerW(nullptr, FALSE, nullptr);
        LARGE_INTEGER due;
        due.QuadPart = -166666; // 16.7 ms, in 100 ns units
        if (frameTimer_) SetWaitableTimer(frameTimer_, &due, 16, nullptr, nullptr, FALSE);
    }
    return frameTimer_;
}

HANDLE Gfx::FrameEvent() {
    if (!frameEvent_) {
        frameEvent_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        wantEvent_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        std::thread([this] { ClockThread(); }).detach();
    }
    return frameEvent_;
}

void Gfx::WantFrames(bool on) {
    if (!frameEvent_) FrameEvent();
    if (want_.exchange(on) != on && on) SetEvent(wantEvent_);
}

double Gfx::FrameTime() {
    double t = 0;
    if (dcomp_) {
        DCOMPOSITION_FRAME_STATISTICS st = {};
        if (SUCCEEDED(dcomp_->GetFrameStatistics(&st)) && st.timeFrequency.QuadPart > 0) {
            t = static_cast<double>(st.nextEstimatedFrameTime.QuadPart) / static_cast<double>(st.timeFrequency.QuadPart);
            if (st.currentCompositionRate.Denominator && st.currentCompositionRate.Numerator) {
                const double hz = static_cast<double>(st.currentCompositionRate.Numerator) / st.currentCompositionRate.Denominator;
                if (hz >= 20 && hz <= 500) refresh_ = 1.0 / hz;
            }
        }
    }
    const double now = mc::Now();
    // Sanity: the estimate must lie between now and a few frames ahead, and never go backwards.
    if (t < now - 0.001 || t > now + 0.1) t = now;
    if (t <= lastFrameTime_) t = lastFrameTime_ + refresh_.load() * 0.5;
    lastFrameTime_ = t;
    return t;
}

void Gfx::ClockThread() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    // The main screen's output, from a factory of our own (the device may be recreated meanwhile).
    ComPtr<IDXGIOutput> output;
    {
        ComPtr<IDXGIFactory1> f;
        if (SUCCEEDED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(f.GetAddressOf())))) {
            HMONITOR primary = mc::HomeMonitor(); // the screen MacClone lives on
            for (UINT i = 0; !output; ++i) {
                ComPtr<IDXGIAdapter1> a;
                if (f->EnumAdapters1(i, &a) == DXGI_ERROR_NOT_FOUND) break;
                for (UINT j = 0;; ++j) {
                    ComPtr<IDXGIOutput> o;
                    if (a->EnumOutputs(j, &o) == DXGI_ERROR_NOT_FOUND) break;
                    DXGI_OUTPUT_DESC d = {};
                    if (SUCCEEDED(o->GetDesc(&d)) && d.Monitor == primary) {
                        output = o;
                        break;
                    }
                }
            }
        }
    }
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, 0x00000002 /*HIGH_RESOLUTION*/, TIMER_ALL_ACCESS);
    if (!timer) timer = CreateWaitableTimerW(nullptr, FALSE, nullptr);
    const bool wine = IsWine();
    clockName_ = (output && !wine) ? L"vblank" : L"timer";
    int quick = 0;
    while (!clockStop_) {
        if (!want_) {
            WaitForSingleObject(wantEvent_, INFINITE);
            continue;
        }
        const double t0 = mc::Now();
        bool ok = false;
        if (output && !wine && quick < 8) ok = SUCCEEDED(output->WaitForVBlank());
        const double took = mc::Now() - t0;
        if (ok && took < 0.002) {
            // Returned at once (screen off, remote session): don't spin, fall back to a timer for a while.
            if (++quick >= 8) clockName_ = L"timer";
            ok = false;
        } else if (ok) {
            quick = 0;
        }
        if (!ok) {
            if (quick >= 8 && ++quick > 600) quick = 0; // try the vblank wait again every ~10 s
            LARGE_INTEGER due;
            due.QuadPart = -static_cast<LONGLONG>(refresh_.load() * 1e7);
            if (timer && SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) WaitForSingleObject(timer, 100);
            else Sleep(16);
        } else {
            clockName_ = L"vblank";
        }
        SetEvent(frameEvent_);
    }
    if (timer) CloseHandle(timer);
}

void Gfx::Register(Surface* s) { surfaces_.push_back(s); }

void Gfx::SetExcludeFromCapture(bool exclude) {
    exclude_ = exclude;
    for (Surface* s : surfaces_) s->ExcludeFromCapture(exclude);
}

void Gfx::Unregister(Surface* s) { surfaces_.erase(std::remove(surfaces_.begin(), surfaces_.end(), s), surfaces_.end()); }

namespace gfx {

ComPtr<IDCompositionAnimation> EaseOut(float a, float b, float seconds) {
    ComPtr<IDCompositionAnimation> an;
    IDCompositionDevice* dev = Gfx::Get().DComp();
    if (!dev || FAILED(dev->CreateAnimation(&an))) return an;
    if (seconds <= 0) {
        an->AddCubic(0, b, 0, 0, 0);
        return an;
    }
    // Cubic ease-out: v(t) = a + d * (3u - 3u^2 + u^3), u = t / seconds.
    const float d = b - a, s = seconds;
    an->AddCubic(0, a, 3 * d / s, -3 * d / (s * s), d / (s * s * s));
    an->End(s, b);
    return an;
}

ComPtr<IDCompositionAnimation> EaseIn(float a, float b, float seconds) {
    ComPtr<IDCompositionAnimation> an;
    IDCompositionDevice* dev = Gfx::Get().DComp();
    if (!dev || FAILED(dev->CreateAnimation(&an))) return an;
    if (seconds <= 0) {
        an->AddCubic(0, b, 0, 0, 0);
        return an;
    }
    // Quadratic ease-in: v(t) = a + d * u^2.
    const float d = b - a, s = seconds;
    an->AddCubic(0, a, 0, d / (s * s), 0);
    an->End(s, b);
    return an;
}

ComPtr<IDCompositionAnimation> Spring(float a, float b, float omega, float zeta) {
    ComPtr<IDCompositionAnimation> an;
    IDCompositionDevice* dev = Gfx::Get().DComp();
    if (!dev || FAILED(dev->CreateAnimation(&an))) return an;
    if (a == b || omega <= 0) {
        an->AddCubic(0, b, 0, 0, 0);
        return an;
    }
    // The spring's exact curve x(t) and speed v(t), sampled and joined by cubic pieces that match
    // both at every joint (Hermite), so the compositor plays it smoothly with no per-frame work.
    zeta = std::max(0.05f, std::min(zeta, 0.999f));
    const double wd = omega * std::sqrt(1.0 - zeta * zeta), k = zeta * omega;
    const double d0 = a - b;
    auto x = [&](double t) { return b + d0 * std::exp(-k * t) * (std::cos(wd * t) + (k / wd) * std::sin(wd * t)); };
    auto v = [&](double t) { return -d0 * std::exp(-k * t) * (omega * omega / wd) * std::sin(wd * t); };
    // Settled when the envelope is under 0.2% of the distance.
    const double settle = std::log(500.0) / k;
    const int n = 16;
    for (int i = 0; i < n; ++i) {
        const double t0 = settle * i / n, t1 = settle * (i + 1) / n, h = t1 - t0;
        const double p0 = x(t0), p1 = x(t1), v0 = v(t0), v1 = v(t1);
        const double c2 = (3 * (p1 - p0) / h - 2 * v0 - v1) / h;
        const double c3 = (2 * (p0 - p1) / h + v0 + v1) / (h * h);
        an->AddCubic(t0, static_cast<float>(p0), static_cast<float>(v0), static_cast<float>(c2), static_cast<float>(c3));
    }
    an->End(settle, b);
    return an;
}

void RegisterClassOnce(const wchar_t* name, HCURSOR cursor) {
    WNDCLASSEXW existing = {};
    existing.cbSize = sizeof(existing);
    if (GetClassInfoExW(GetModuleHandleW(nullptr), name, &existing)) return;
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = DefWindowProcW; // replaced per window by Surface
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = cursor ? cursor : LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1));
    wc.lpszClassName = name;
    RegisterClassExW(&wc);
}

} // namespace gfx

// ---------------------------------------------------------------------------------------------
// Surface

Surface::~Surface() {
    Gfx::Get().Unregister(this);
    ReleaseGraphics();
    if (hwnd_) {
        SetWindowLongPtrW(hwnd_, GWLP_USERDATA, 0);
        DestroyWindow(hwnd_);
    }
}

// Windows 11 (and tools that restyle every window) can give a top-level window an accent-coloured
// border, rounded corners, a system backdrop or a frame shadow. MacClone draws its own glass and
// shadow inside a transparent window, so any of those shows as a coloured rectangle and a dim sheet
// around the panel. Turn all of them off; each call just fails where Windows doesn't know it.
void Surface::StripSystemFrame() {
    if (!hwnd_) return;
    const DWORD kBorderColor = 34, kCorner = 33, kNcPolicy = 2, kBackdrop = 38, kDarkMode = 20;
    const COLORREF none = 0xFFFFFFFE;           // DWMWA_COLOR_NONE
    const int doNotRound = 1, disabled = 1, noBackdrop = 1, dark = 1;
    DwmSetWindowAttribute(hwnd_, kNcPolicy, &disabled, sizeof(disabled));
    DwmSetWindowAttribute(hwnd_, kBorderColor, &none, sizeof(none));
    DwmSetWindowAttribute(hwnd_, kCorner, &doNotRound, sizeof(doNotRound));
    DwmSetWindowAttribute(hwnd_, kBackdrop, &noBackdrop, sizeof(noBackdrop));
    DwmSetWindowAttribute(hwnd_, kDarkMode, &dark, sizeof(dark));
    const MARGINS zero = {0, 0, 0, 0};
    DwmExtendFrameIntoClientArea(hwnd_, &zero);
}

bool Surface::CreateWindowFor(const wchar_t* className, DWORD exStyle, DWORD style, HWND owner, const wchar_t* title) {
    gfx::RegisterClassOnce(className);
    exStyle |= Gfx::Get().Layered() ? WS_EX_LAYERED : WS_EX_NOREDIRECTIONBITMAP;
    hwnd_ = CreateWindowExW(exStyle, className, title, style, 0, 0, 1, 1, owner, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!hwnd_) return false;
    SetWindowLongPtrW(hwnd_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    SetWindowLongPtrW(hwnd_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&Surface::Proc));
    StripSystemFrame();
    UpdateScale();
    Gfx::Get().Register(this);
    if (Gfx::Get().ExcludingFromCapture()) ExcludeFromCapture(true);
    return CreateGraphics();
}

LRESULT CALLBACK Surface::Proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    auto self = reinterpret_cast<Surface*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (!self) return DefWindowProcW(h, m, w, l);
    return self->Handle(m, w, l);
}

LRESULT Surface::Handle(UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_TIMER:
        if (w == kCloseTimer) {
            KillTimer(hwnd_, kCloseTimer);
            if (closing_) {
                closing_ = false;
                ShowWindow(hwnd_, SW_HIDE);
                visible_ = false;
                ResetMotion();
                OnHidden();
                if (!KeepWhileHidden()) SetTimer(hwnd_, kReleaseTimer, kReleaseAfterMs, nullptr);
            }
            return 0;
        }
        if (w == kReleaseTimer) {
            KillTimer(hwnd_, kReleaseTimer);
            if (!visible_) ReleaseWhileHidden();
            return 0;
        }
        break;
    case WM_DPICHANGED:
        UpdateScale();
        OnScaleChanged();
        dirty_ = true;
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_NCACTIVATE:
        // Some window tweakers re-apply their border when a window becomes active; take it off again.
        StripSystemFrame();
        return TRUE;
    case WM_NCPAINT:
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd_, &ps);
        EndPaint(hwnd_, &ps);
        dirty_ = true;
        return 0;
    }
    }
    return DefWindowProcW(hwnd_, m, w, l);
}

void Surface::UpdateScale() {
    UINT dpi = hwnd_ ? GetDpiForWindow(hwnd_) : 96;
    if (!dpi) dpi = 96;
    scale_ = dpi / 96.0f;
}

void Surface::SetBounds(int x, int y, int w, int h) {
    w = std::max(1, w);
    h = std::max(1, h);
    if (x == x_ && y == y_ && w == w_ && h == h_) return;
    const bool resized = w != w_ || h != h_;
    x_ = x;
    y_ = y;
    w_ = w;
    h_ = h;
    SetWindowPos(hwnd_, nullptr, x, y, w, h, SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOOWNERZORDER);
    if (resized) {
        dirty_ = true;
        if (hitSet_) {
            std::vector<HitShape> keep = shapes_;
            shapes_.clear();
            hitSet_ = false;
            SetHitShapes(keep);
        }
    }
}

void Surface::Show(bool show, bool activate) {
    if (show) {
        KillTimer(hwnd_, kCloseTimer);
        KillTimer(hwnd_, kReleaseTimer);
        closing_ = false;
        // After a release the visual is made again first, so an opening animation started right
        // after this has something to move.
        if (!visual_ && !Gfx::Get().Layered()) CreateGraphics();
        const LONG_PTR ex = GetWindowLongPtrW(hwnd_, GWL_EXSTYLE);
        if (activate) {
            StripSystemFrame();
            ShowWindow(hwnd_, SW_SHOW);
            SetForegroundWindow(hwnd_);
        } else {
            SetWindowPos(hwnd_, (ex & WS_EX_TOPMOST) ? HWND_TOPMOST : nullptr, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW |
                             ((ex & WS_EX_TOPMOST) ? 0 : SWP_NOZORDER));
        }
        visible_ = true;
        dirty_ = true;
    } else {
        KillTimer(hwnd_, kCloseTimer);
        closing_ = false;
        if (visible_) {
            ShowWindow(hwnd_, SW_HIDE);
            visible_ = false;
            ResetMotion();
            OnHidden();
            if (!KeepWhileHidden()) SetTimer(hwnd_, kReleaseTimer, kReleaseAfterMs, nullptr);
        }
    }
}

void Surface::ReleaseWhileHidden() {
    if (visible_) return;
    const bool had = HoldsGraphics();
    ReleaseGraphics();
    DropCaches();
    dirty_ = true;
    Gfx& g = Gfx::Get();
    if (!g.Layered()) g.Commit();
    if (had) g.Released();
}

bool Surface::NeedsFrame() {
    if (!visible_ || !hwnd_) return false;
    return dirty_ || Animating() || motion_.on;
}

void Gfx::Trim() {
    if (d2dDevice_) d2dDevice_->ClearResources(0);
    ComPtr<IDXGIDevice3> dxgi3;
    if (dxgiDevice_ && SUCCEEDED(dxgiDevice_.As(&dxgi3))) {
        ComPtr<ID3D11DeviceContext> ctx;
        if (d3d_) d3d_->GetImmediateContext(&ctx);
        if (ctx) ctx->ClearState(); // Direct2D sets its state again on every draw
        dxgi3->Trim();
    }
}

bool Surface::CreateGraphics() {
    Gfx& g = Gfx::Get();
    if (g.Layered()) {
        dirty_ = true;
        return hwnd_ != nullptr;
    }
    if (!g.DComp() || !hwnd_) return false;
    if (!ctarget_ && FAILED(g.DComp()->CreateTargetForHwnd(hwnd_, TRUE, &ctarget_))) return false;
    if (!visual_ && FAILED(g.DComp()->CreateVisual(&visual_))) return false;
    ctarget_->SetRoot(visual_.Get());
    dirty_ = true;
    return true;
}

void Surface::ReleaseGraphics() {
    if (Gfx::Get().DC()) Gfx::Get().DC()->SetTarget(nullptr);
    target_.Reset();
    if (visual_) visual_->SetContent(nullptr);
    visual_.Reset();
    ctarget_.Reset();
    swap_.Reset();
    swapW_ = swapH_ = 0;
    cpu_.Reset();
    if (memDC_) {
        SelectObject(memDC_, oldBmp_);
        DeleteDC(memDC_);
        memDC_ = nullptr;
    }
    if (dib_) DeleteObject(dib_);
    dib_ = nullptr;
    bits_ = nullptr;
}

bool Surface::EnsureSwapChain() {
    Gfx& g = Gfx::Get();
    if (!g.Ok()) return false;
    if (g.Layered()) {
        const UINT w = static_cast<UINT>(std::max(1, w_)), h = static_cast<UINT>(std::max(1, h_));
        if (target_ && cpu_ && dib_ && w == swapW_ && h == swapH_) return true;
        ReleaseGraphics();
        target_ = g.MakeTarget(w, h);
        D2D1_BITMAP_PROPERTIES1 props = {};
        props.pixelFormat = {DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED};
        props.dpiX = props.dpiY = 96.0f;
        props.bitmapOptions = D2D1_BITMAP_OPTIONS_CPU_READ | D2D1_BITMAP_OPTIONS_CANNOT_DRAW;
        g.DC()->CreateBitmap(D2D1::SizeU(w, h), nullptr, 0, &props, &cpu_);
        BITMAPINFO bi = {};
        bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
        bi.bmiHeader.biWidth = static_cast<LONG>(w);
        bi.bmiHeader.biHeight = -static_cast<LONG>(h);
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        HDC screen = GetDC(nullptr);
        dib_ = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits_, nullptr, 0);
        memDC_ = CreateCompatibleDC(screen);
        ReleaseDC(nullptr, screen);
        if (memDC_ && dib_) oldBmp_ = SelectObject(memDC_, dib_);
        swapW_ = w;
        swapH_ = h;
        return target_ && cpu_ && dib_ && memDC_;
    }
    if (!visual_ && !CreateGraphics()) return false;
    const UINT w = static_cast<UINT>(std::max(1, w_)), h = static_cast<UINT>(std::max(1, h_));
    if (swap_ && w == swapW_ && h == swapH_ && target_) return true;
    if (swap_) {
        g.DC()->SetTarget(nullptr);
        target_.Reset();
        if (SUCCEEDED(swap_->ResizeBuffers(2, w, h, DXGI_FORMAT_B8G8R8A8_UNORM, swapFlags_))) {
            swapW_ = w;
            swapH_ = h;
            return CreateTarget();
        }
        swap_.Reset();
    }
    DXGI_SWAP_CHAIN_DESC1 desc = {};
    desc.Width = w;
    desc.Height = h;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.Scaling = DXGI_SCALING_STRETCH;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    desc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
    // Frames are paced by the shared frame clock (one per refresh for all windows), so the swap
    // chain itself never has to be waited on.
    swapFlags_ = 0;
    desc.Flags = 0;
    if (FAILED(g.Dxgi()->CreateSwapChainForComposition(g.D3D(), &desc, nullptr, &swap_))) return false;
    swapW_ = w;
    swapH_ = h;
    visual_->SetContent(swap_.Get());
    g.Commit();
    return CreateTarget();
}

bool Surface::CreateTarget() {
    ComPtr<IDXGISurface> surface;
    if (FAILED(swap_->GetBuffer(0, __uuidof(IDXGISurface), reinterpret_cast<void**>(surface.GetAddressOf()))))
        return false;
    D2D1_BITMAP_PROPERTIES1 props = {};
    props.pixelFormat = {DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED};
    props.dpiX = 96.0f;
    props.dpiY = 96.0f;
    props.bitmapOptions = D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW;
    return SUCCEEDED(Gfx::Get().DC()->CreateBitmapFromDxgiSurface(surface.Get(), &props, &target_));
}

void Surface::Render(double now, float dt) {
    Gfx& g = Gfx::Get();
    Tick(now, dt);
    if (g.Lost()) return;
    if (!EnsureSwapChain()) {
        g.SetLost();
        return;
    }
    if (g.Layered()) {
        // The main loop already waited for the shared frame timer.
        const bool content = dirty_ || Animating();
        if (!content) {
            PresentLayered(false);
            return;
        }
        ID2D1DeviceContext* dc = g.DC();
        dc->SetTarget(target_.Get());
        dc->BeginDraw();
        dc->SetTransform(D2D1::Matrix3x2F::Identity());
        dc->Clear(D2D1::ColorF(0, 0, 0, 0));
        const double t0 = mc::Now();
        Draw(dc);
        const double t1 = mc::Now();
        const HRESULT hr = dc->EndDraw();
        const double t2 = mc::Now();
        dc->SetTarget(nullptr);
        dirty_ = false;
        if (hr == static_cast<HRESULT>(D2DERR_RECREATE_TARGET)) {
            g.SetLost();
            return;
        }
        PresentLayered(true);
        auto& tm = g.Times();
        tm.build += (t1 - t0) * 1000.0;
        tm.finish += (t2 - t1) * 1000.0;
        tm.present += (mc::Now() - t2) * 1000.0;
        ++tm.draws;
        return;
    }
    ID2D1DeviceContext* dc = g.DC();
    dc->SetTarget(target_.Get());
    dc->BeginDraw();
    dc->SetTransform(D2D1::Matrix3x2F::Identity());
    dc->Clear(D2D1::ColorF(0, 0, 0, 0));
    const double t0 = mc::Now();
    Draw(dc);
    const double t1 = mc::Now();
    HRESULT hr = dc->EndDraw();
    const double t2 = mc::Now();
    dc->SetTarget(nullptr);
    dirty_ = false;
    if (hr == static_cast<HRESULT>(D2DERR_RECREATE_TARGET)) {
        g.SetLost();
        return;
    }
    hr = swap_->Present(1, 0);
    if (pendingOpen_.on) StartOpenAnimation();
    auto& tm = g.Times();
    tm.build += (t1 - t0) * 1000.0;
    tm.finish += (t2 - t1) * 1000.0;
    tm.present += (mc::Now() - t2) * 1000.0;
    ++tm.draws;
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) g.SetLost();
}

void Surface::SetHitRects(const std::vector<RECT>& rects) {
    std::vector<HitShape> shapes;
    for (const auto& rc : rects) shapes.push_back(HitShape{rc, 0, 0});
    SetHitShapes(shapes);
}

void Surface::SetHitShapes(const std::vector<HitShape>& shapes) {
    auto same = [](const HitShape& a, const HitShape& b) {
        return memcmp(&a.r, &b.r, sizeof(RECT)) == 0 && std::fabs(a.radius - b.radius) < 0.01f && std::fabs(a.shadow - b.shadow) < 0.01f;
    };
    if (hitSet_ && shapes.size() == shapes_.size() && std::equal(shapes.begin(), shapes.end(), shapes_.begin(), same)) return;
    HRGN rgn = CreateRectRgn(0, 0, 0, 0);
    hitRects_.clear();
    for (const auto& sh : shapes) {
        const RECT& rc = sh.r;
        HRGN part;
        if (sh.radius <= 0.5f && sh.shadow <= 0.5f) {
            part = CreateRectRgnIndirect(&rc);
        } else {
            // The outline of the shadow: the panel moved down by oy and grown by the shadow size,
            // with the corner radius grown by the same amount. One extra pixel all round keeps the
            // panel's own soft (antialiased) edge inside the region.
            const gfx::Reach k = gfx::ShadowReach(sh.shadow);
            const float grow = sh.shadow + 1.0f;
            const int l = static_cast<int>(std::floor(rc.left - grow));
            const int t = static_cast<int>(std::floor(rc.top + k.oy - grow));
            const int r = static_cast<int>(std::ceil(rc.right + grow));
            const int b = static_cast<int>(std::ceil(rc.bottom + k.oy + grow));
            const int d = static_cast<int>(std::ceil(2 * (sh.radius + grow)));
            // CreateRoundRectRgn leaves out the right and bottom edges, hence the + 1.
            part = CreateRoundRectRgn(l, t, r + 1, b + 1, d, d);
        }
        CombineRgn(rgn, rgn, part, RGN_OR);
        DeleteObject(part);
        hitRects_.push_back(rc);
    }
    SetWindowRgn(hwnd_, rgn, FALSE); // the window owns the region now
    shapes_ = shapes;
    hitSet_ = true;
}

bool Surface::InSolid(int x, int y) const {
    if (!hitSet_ || shapes_.empty()) return true;
    for (const auto& sh : shapes_) {
        const RECT& r = sh.r;
        if (x < r.left || x >= r.right || y < r.top || y >= r.bottom) continue;
        const float rad = sh.radius;
        if (rad <= 0.5f) return true;
        // Inside the box: also inside the rounded corners?
        const float cx = std::clamp(x + 0.5f, r.left + rad, r.right - rad), cy = std::clamp(y + 0.5f, r.top + rad, r.bottom - rad);
        const float dx = x + 0.5f - cx, dy = y + 0.5f - cy;
        if (dx * dx + dy * dy <= rad * rad) return true;
    }
    return false;
}

void Surface::ClearHitRects() {
    if (!hitSet_) return;
    SetWindowRgn(hwnd_, nullptr, FALSE);
    hitRects_.clear();
    shapes_.clear();
    hitSet_ = false;
}

void Surface::AnimateOpen(float fromScale, float originX, float originY, float seconds, float fromDy) {
    Gfx& g = Gfx::Get();
    if (g.Layered()) {
        // Fallback: fade and slide only (the scale needs the compositor).
        motion_ = Motion{seconds > 0, mc::Now(), seconds, 0.0f, 1.0f, fromDy, 0.0f};
        if (!motion_.on) ResetMotion();
        return;
    }
    if (!visual_ || !g.DComp()) return;
    if (seconds <= 0) {
        ResetMotion();
        return;
    }
    // Hold the window at its starting look (invisible) until its first frame is presented; the
    // animation itself starts in Render right after that Present.
    pendingOpen_ = PendingOpen{true, fromScale, originX, originY, seconds, fromDy, 0.0f, true};
    ComPtr<IDCompositionEffectGroup> fx;
    if (SUCCEEDED(g.DComp()->CreateEffectGroup(&fx))) {
        fx->SetOpacity(0.0f);
        visual_->SetEffect(fx.Get());
    }
    g.Commit();
    dirty_ = true;
}

void Surface::StartOpenAnimation() {
    Gfx& g = Gfx::Get();
    const PendingOpen p = pendingOpen_;
    pendingOpen_.on = false;
    if (!visual_ || !g.DComp()) return;
    ComPtr<IDCompositionScaleTransform> sc;
    ComPtr<IDCompositionTranslateTransform> tr;
    ComPtr<IDCompositionEffectGroup> fx;
    if (FAILED(g.DComp()->CreateScaleTransform(&sc)) || FAILED(g.DComp()->CreateTranslateTransform(&tr)) ||
        FAILED(g.DComp()->CreateEffectGroup(&fx))) {
        ResetMotion();
        return;
    }
    // Scale and slide ride a spring (a quick start and a soft landing, like macOS); the fade is
    // shorter so the panel is solid while it settles. The spring's speed follows the requested time.
    const float omega = 7.5f / std::max(0.08f, p.seconds);
    sc->SetCenterX(p.ox);
    sc->SetCenterY(p.oy);
    if (p.fromScale != 1.0f) {
        auto s = gfx::Spring(p.fromScale, 1.0f, omega, 0.86f);
        sc->SetScaleX(s.Get());
        sc->SetScaleY(s.Get());
    }
    if (p.fromDx != 0) tr->SetOffsetX(gfx::Spring(p.fromDx, 0.0f, omega, 0.86f).Get());
    else tr->SetOffsetX(0.0f);
    if (p.fromDy != 0) tr->SetOffsetY(gfx::Spring(p.fromDy, 0.0f, omega, 0.86f).Get());
    else tr->SetOffsetY(0.0f);
    if (p.fade) fx->SetOpacity(gfx::EaseOut(0.0f, 1.0f, p.seconds * 0.7f).Get());
    else fx->SetOpacity(1.0f);
    IDCompositionTransform* parts[] = {sc.Get(), tr.Get()};
    ComPtr<IDCompositionTransform> group;
    if (SUCCEEDED(g.DComp()->CreateTransformGroup(parts, 2, &group))) visual_->SetTransform(group.Get());
    visual_->SetEffect(fx.Get());
    g.Commit();
}

void Surface::AnimateClose(float toScale, float seconds, float toDy) {
    Gfx& g = Gfx::Get();
    if (!visible_) return;
    if (g.Layered() && seconds > 0) {
        motion_ = Motion{true, mc::Now(), seconds, 1.0f, 0.0f, 0.0f, toDy};
        closing_ = true;
        SetTimer(hwnd_, kCloseTimer, static_cast<UINT>(seconds * 1000) + 10, nullptr);
        return;
    }
    if (seconds <= 0 || !visual_ || !g.DComp()) {
        Show(false);
        return;
    }
    ComPtr<IDCompositionScaleTransform> sc;
    ComPtr<IDCompositionTranslateTransform> tr;
    ComPtr<IDCompositionEffectGroup> fx;
    if (FAILED(g.DComp()->CreateScaleTransform(&sc)) || FAILED(g.DComp()->CreateTranslateTransform(&tr)) ||
        FAILED(g.DComp()->CreateEffectGroup(&fx))) {
        Show(false);
        return;
    }
    pendingOpen_.on = false;
    sc->SetCenterX(w_ * 0.5f);
    sc->SetCenterY(h_ * 0.5f);
    auto s = gfx::EaseIn(1.0f, toScale, seconds);
    sc->SetScaleX(s.Get());
    sc->SetScaleY(s.Get());
    tr->SetOffsetX(0.0f);
    tr->SetOffsetY(gfx::EaseIn(0.0f, toDy, seconds).Get());
    // Fade out with an ease-out so the panel lets go at once, then trails off.
    fx->SetOpacity(gfx::EaseOut(1.0f, 0.0f, seconds).Get());
    IDCompositionTransform* parts[] = {sc.Get(), tr.Get()};
    ComPtr<IDCompositionTransform> group;
    if (SUCCEEDED(g.DComp()->CreateTransformGroup(parts, 2, &group))) visual_->SetTransform(group.Get());
    visual_->SetEffect(fx.Get());
    g.Commit();
    closing_ = true;
    SetTimer(hwnd_, kCloseTimer, static_cast<UINT>(seconds * 1000) + 10, nullptr);
}

void Surface::AnimateSlideIn(float fromDx, float fromDy, float seconds, bool fadeIn) {
    Gfx& g = Gfx::Get();
    KillTimer(hwnd_, kCloseTimer);
    closing_ = false;
    if (g.Layered()) {
        motion_ = Motion{seconds > 0, mc::Now(), seconds, fadeIn ? 0.0f : 1.0f, 1.0f, fromDy, 0.0f, fromDx, 0.0f};
        if (!motion_.on) ResetMotion();
        return;
    }
    if (!visual_ || !g.DComp()) return;
    if (seconds <= 0) {
        ResetMotion();
        return;
    }
    pendingOpen_ = PendingOpen{true, 1.0f, 0.0f, 0.0f, seconds, fromDy, fromDx, fadeIn};
    if (visible_ && !dirty_) {
        StartOpenAnimation(); // the picture is already up: move it now
        return;
    }
    // Wait for the first frame, holding the picture at its starting place.
    ComPtr<IDCompositionTranslateTransform> tr;
    if (SUCCEEDED(g.DComp()->CreateTranslateTransform(&tr))) {
        tr->SetOffsetX(fromDx);
        tr->SetOffsetY(fromDy);
        visual_->SetTransform(tr.Get());
    }
    ComPtr<IDCompositionEffectGroup> fx;
    if (fadeIn && SUCCEEDED(g.DComp()->CreateEffectGroup(&fx))) {
        fx->SetOpacity(0.0f);
        visual_->SetEffect(fx.Get());
    }
    g.Commit();
    dirty_ = true;
}

void Surface::AnimateSlideOut(float toDx, float toDy, float seconds) {
    Gfx& g = Gfx::Get();
    if (!visible_) return;
    pendingOpen_.on = false;
    if (g.Layered() && seconds > 0) {
        motion_ = Motion{true, mc::Now(), seconds, 1.0f, 0.0f, 0.0f, toDy, 0.0f, toDx};
        closing_ = true;
        SetTimer(hwnd_, kCloseTimer, static_cast<UINT>(seconds * 1000) + 10, nullptr);
        return;
    }
    ComPtr<IDCompositionTranslateTransform> tr;
    ComPtr<IDCompositionEffectGroup> fx;
    if (seconds <= 0 || !visual_ || !g.DComp() || FAILED(g.DComp()->CreateTranslateTransform(&tr)) ||
        FAILED(g.DComp()->CreateEffectGroup(&fx))) {
        Show(false);
        return;
    }
    tr->SetOffsetX(gfx::EaseIn(0.0f, toDx, seconds).Get());
    tr->SetOffsetY(gfx::EaseIn(0.0f, toDy, seconds).Get());
    fx->SetOpacity(gfx::EaseIn(1.0f, 0.0f, seconds).Get());
    visual_->SetTransform(tr.Get());
    visual_->SetEffect(fx.Get());
    g.Commit();
    closing_ = true;
    SetTimer(hwnd_, kCloseTimer, static_cast<UINT>(seconds * 1000) + 10, nullptr);
}

void Surface::ResetMotion() {
    pendingOpen_.on = false;
    if (Gfx::Get().Layered()) {
        motion_ = Motion{};
        lastAlpha_ = 255;
        lastDy_ = 0;
        lastDx_ = 0;
        return;
    }
    if (!visual_) return;
    visual_->SetTransform(D2D1::Matrix3x2F::Identity());
    visual_->SetEffect(nullptr);
    Gfx::Get().Commit();
}

void Surface::ExcludeFromCapture(bool exclude) {
    if (hwnd_) SetWindowDisplayAffinity(hwnd_, exclude ? WDA_EXCLUDEFROMCAPTURE : WDA_NONE);
}

// ---------------------------------------------------------------------------------------------
// Layered fallback

float Surface::MotionAlpha(double now, float* dy, float* dx) {
    *dy = 0;
    if (dx) *dx = 0;
    if (!motion_.on) return 1.0f;
    const float t = motion_.seconds > 0 ? static_cast<float>((now - motion_.start) / motion_.seconds) : 1.0f;
    const float u = std::min(1.0f, std::max(0.0f, t));
    const float e = 1.0f - (1.0f - u) * (1.0f - u) * (1.0f - u); // ease-out cubic, like the compositor path
    *dy = motion_.fromDy + (motion_.toDy - motion_.fromDy) * e;
    if (dx) *dx = motion_.fromDx + (motion_.toDx - motion_.fromDx) * e;
    const float a = motion_.fromA + (motion_.toA - motion_.fromA) * std::min(1.0f, e * 1.25f);
    if (u >= 1.0f && motion_.toA >= 1.0f) motion_.on = false; // opening finished; closing ends on its timer
    return a;
}

bool Surface::PresentLayered(bool contentChanged) {
    if (!dib_ || !memDC_) return false;
    if (contentChanged) {
        const D2D1_POINT_2U origin = {0, 0};
        const D2D1_RECT_U all = {0, 0, swapW_, swapH_};
        if (FAILED(cpu_->CopyFromBitmap(&origin, target_.Get(), &all))) return false;
        D2D1_MAPPED_RECT m;
        if (FAILED(cpu_->Map(D2D1_MAP_OPTIONS_READ, &m))) return false;
        for (UINT y = 0; y < swapH_; ++y)
            memcpy(static_cast<BYTE*>(bits_) + y * swapW_ * 4, m.bits + y * m.pitch, swapW_ * 4);
        cpu_->Unmap();
    }
    float dy, dx;
    const float a = MotionAlpha(mc::Now(), &dy, &dx);
    const BYTE alpha = static_cast<BYTE>(std::lround(std::min(1.0f, std::max(0.0f, a)) * 255));
    const int idy = static_cast<int>(std::lround(dy)), idx = static_cast<int>(std::lround(dx));
    if (!contentChanged && alpha == lastAlpha_ && idy == lastDy_ && idx == lastDx_) return true;
    BLENDFUNCTION bf = {AC_SRC_OVER, 0, alpha, AC_SRC_ALPHA};
    POINT dst = {x_ + idx, y_ + idy};
    SIZE size = {static_cast<LONG>(swapW_), static_cast<LONG>(swapH_)};
    POINT src = {0, 0};
    UpdateLayeredWindow(hwnd_, nullptr, &dst, &size, contentChanged ? memDC_ : nullptr, contentChanged ? &src : nullptr, 0, &bf,
                        ULW_ALPHA);
    lastAlpha_ = alpha;
    lastDy_ = idy;
    lastDx_ = idx;
    return true;
}

bool Surface::SaveFramePng(const std::wstring& path) {
    if (!bits_ || !swapW_) return false;
    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))) return false;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapEncoder> enc;
    ComPtr<IWICBitmapFrameEncode> frame;
    if (FAILED(wic->CreateStream(&stream)) || FAILED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) ||
        FAILED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) || FAILED(enc->Initialize(stream.Get(), WICBitmapEncoderNoCache)) ||
        FAILED(enc->CreateNewFrame(&frame, nullptr)) || FAILED(frame->Initialize(nullptr)))
        return false;
    frame->SetSize(swapW_, swapH_);
    // Windows shows only what is inside the window's region; the picture saved for the tests
    // shows exactly that, so a square corner or a cut shadow shows up in them too.
    std::vector<BYTE> clipped;
    if (hitSet_) {
        clipped.assign(static_cast<const BYTE*>(bits_), static_cast<const BYTE*>(bits_) + static_cast<size_t>(swapW_) * swapH_ * 4);
        HRGN rgn = CreateRectRgn(0, 0, 0, 0);
        if (GetWindowRgn(hwnd_, rgn) != ERROR) {
            for (UINT y = 0; y < swapH_; ++y)
                for (UINT x = 0; x < swapW_; ++x)
                    if (!PtInRegion(rgn, static_cast<int>(x), static_cast<int>(y)))
                        memset(&clipped[(static_cast<size_t>(y) * swapW_ + x) * 4], 0, 4);
        }
        DeleteObject(rgn);
    }
    const void* src = clipped.empty() ? bits_ : static_cast<const void*>(clipped.data());
    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppPBGRA;
    frame->SetPixelFormat(&fmt);
    if (fmt != GUID_WICPixelFormat32bppPBGRA) {
        // The encoder wants straight alpha: convert a copy.
        std::vector<BYTE> px(static_cast<size_t>(swapW_) * swapH_ * 4);
        const BYTE* in = static_cast<const BYTE*>(src);
        for (size_t i = 0; i < px.size(); i += 4) {
            const BYTE a = in[i + 3];
            for (int c = 0; c < 3; ++c) px[i + c] = a ? static_cast<BYTE>(std::min(255, in[i + c] * 255 / a)) : 0;
            px[i + 3] = a;
        }
        frame->WritePixels(swapH_, swapW_ * 4, static_cast<UINT>(px.size()), px.data());
    } else {
        frame->WritePixels(swapH_, swapW_ * 4, swapW_ * swapH_ * 4, static_cast<BYTE*>(const_cast<void*>(src)));
    }
    return SUCCEEDED(frame->Commit()) && SUCCEEDED(enc->Commit());
}
