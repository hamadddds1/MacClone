#include "quicklook.h"
#include "app.h"
#include "apps.h"
#include "ocr.h"
#include "switcher.h"

#include <exdisp.h>
#include <shlguid.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <wincodec.h>

#include <algorithm>
#include <cmath>
#include <thread>

using namespace ui;

namespace ql {
namespace {
bool HasExt(const std::wstring& path, std::initializer_list<const wchar_t*> exts) {
    const wchar_t* dot = PathFindExtensionW(path.c_str());
    if (!dot || !*dot) return false;
    for (const wchar_t* e : exts)
        if (!lstrcmpiW(dot + 1, e)) return true;
    return false;
}

bool IsPicture(const std::wstring& p) {
    return HasExt(p, {L"jpg", L"jpeg", L"jfif", L"png", L"bmp", L"gif", L"tif", L"tiff", L"ico", L"webp", L"heic", L"heif", L"jxr", L"wdp", L"dds"});
}

bool IsTextName(const std::wstring& p) {
    return HasExt(p, {L"txt", L"md", L"markdown", L"log", L"json", L"xml", L"csv", L"tsv", L"ini", L"cfg", L"conf", L"yaml", L"yml",
                      L"toml", L"c", L"cc", L"cpp", L"cxx", L"h", L"hpp", L"cs", L"js", L"mjs", L"ts", L"tsx", L"jsx", L"py", L"java",
                      L"go", L"rs", L"rb", L"php", L"html", L"htm", L"css", L"scss", L"sh", L"bat", L"cmd", L"ps1", L"sql", L"lua",
                      L"kt", L"swift", L"gradle", L"properties", L"env", L"gitignore", L"srt", L"vtt", L"reg", L"nfo"});
}

std::wstring SizeText(ULONGLONG b) {
    wchar_t buf[64];
    if (b < 1024) swprintf(buf, 64, L"%llu bytes", b);
    else if (b < 1024ull * 1024) swprintf(buf, 64, L"%.0f KB", b / 1024.0);
    else if (b < 1024ull * 1024 * 1024) swprintf(buf, 64, L"%.1f MB", b / (1024.0 * 1024));
    else swprintf(buf, 64, L"%.2f GB", b / (1024.0 * 1024 * 1024));
    return buf;
}

std::wstring DateText(const FILETIME& ft) {
    FILETIME local;
    SYSTEMTIME st;
    if (!FileTimeToLocalFileTime(&ft, &local) || !FileTimeToSystemTime(&local, &st)) return L"";
    wchar_t d[64] = {}, t[32] = {};
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &st, L"d MMM yyyy", d, 64, nullptr);
    GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &st, nullptr, t, 32);
    return std::wstring(d) + L", " + t;
}

bool DecodePicture(const std::wstring& path, int maxPx, Preview& out) {
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IWICBitmapDecoder> dec;
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) ||
        FAILED(wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)) ||
        FAILED(dec->GetFrame(0, &frame)))
        return false;
    UINT w = 0, h = 0;
    frame->GetSize(&w, &h);
    if (!w || !h) return false;
    out.imgW = static_cast<int>(w);
    out.imgH = static_cast<int>(h);
    IWICBitmapSource* src = frame.Get();
    ComPtr<IWICBitmapScaler> scaler;
    const float k = std::min(1.0f, static_cast<float>(maxPx) / std::max(w, h));
    UINT sw = w, sh = h;
    if (k < 1.0f && SUCCEEDED(wic->CreateBitmapScaler(&scaler))) {
        sw = std::max(1u, static_cast<UINT>(w * k));
        sh = std::max(1u, static_cast<UINT>(h * k));
        if (SUCCEEDED(scaler->Initialize(frame.Get(), sw, sh, WICBitmapInterpolationModeFant))) src = scaler.Get();
        else sw = w, sh = h;
    }
    ComPtr<IWICFormatConverter> conv;
    if (FAILED(wic->CreateFormatConverter(&conv)) ||
        FAILED(conv->Initialize(src, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeMedianCut)))
        return false;
    out.px.w = static_cast<int>(sw);
    out.px.h = static_cast<int>(sh);
    out.px.px.assign(static_cast<size_t>(sw) * sh * 4, 0);
    if (FAILED(conv->CopyPixels(nullptr, sw * 4, static_cast<UINT>(out.px.px.size()), out.px.px.data()))) {
        out.px = IconPixels{};
        return false;
    }
    return true;
}

// Text as it would show: UTF-8 or UTF-16 (with its mark), tabs as spaces, very long lines cut.
bool ReadText(const std::wstring& path, Preview& out, bool mustLookLikeText) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    std::string buf(64 * 1024, '\0');
    DWORD got = 0;
    const BOOL ok = ReadFile(f, buf.data(), static_cast<DWORD>(buf.size()), &got, nullptr);
    LARGE_INTEGER size = {};
    GetFileSizeEx(f, &size);
    CloseHandle(f);
    if (!ok) return false;
    buf.resize(got);
    std::wstring text;
    if (got >= 2 && static_cast<uint8_t>(buf[0]) == 0xFF && static_cast<uint8_t>(buf[1]) == 0xFE) {
        text.assign(reinterpret_cast<const wchar_t*>(buf.data() + 2), (got - 2) / 2);
    } else {
        size_t start = (got >= 3 && static_cast<uint8_t>(buf[0]) == 0xEF && static_cast<uint8_t>(buf[1]) == 0xBB && static_cast<uint8_t>(buf[2]) == 0xBF) ? 3 : 0;
        if (mustLookLikeText && memchr(buf.data(), 0, std::min<size_t>(buf.size(), 4096))) return false;
        const int n = MultiByteToWideChar(CP_UTF8, 0, buf.data() + start, static_cast<int>(buf.size() - start), nullptr, 0);
        text.resize(n);
        MultiByteToWideChar(CP_UTF8, 0, buf.data() + start, static_cast<int>(buf.size() - start), text.data(), n);
    }
    out.lines.clear();
    std::wstring line;
    for (wchar_t c : text) {
        if (c == L'\r') continue;
        if (c == L'\n') {
            out.lines.push_back(line);
            line.clear();
            if (out.lines.size() >= 600) break;
            continue;
        }
        if (c == L'\t') line += L"    ";
        else if (line.size() < 400) line += c;
    }
    if (!line.empty() && out.lines.size() < 600) out.lines.push_back(line);
    out.more = static_cast<ULONGLONG>(size.QuadPart) > got || out.lines.size() >= 600;
    return true;
}

bool ShellPicture(const std::wstring& path, int px, SIIGBF flags, IconPixels& out) {
    ComPtr<IShellItemImageFactory> f;
    if (FAILED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&f)))) return false;
    HBITMAP hb = nullptr;
    if (FAILED(f->GetImage(SIZE{px, px}, flags, &hb)) || !hb) return false;
    const bool ok = apps::PixelsFromBitmap(hb, out);
    DeleteObject(hb);
    return ok;
}
} // namespace

bool Load(const std::wstring& path, int maxPx, Preview& out) {
    out = Preview{};
    out.path = path;
    out.name = PathFindFileNameW(path.c_str());
    WIN32_FILE_ATTRIBUTE_DATA fa = {};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fa)) return false;
    SHFILEINFOW sfi = {};
    if (SHGetFileInfoW(path.c_str(), fa.dwFileAttributes, &sfi, sizeof(sfi), SHGFI_TYPENAME | SHGFI_USEFILEATTRIBUTES)) out.type = sfi.szTypeName;
    const std::wstring when = DateText(fa.ftLastWriteTime);
    if (fa.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
        out.kind = Preview::Folder;
        int n = 0;
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileExW((path + L"\\*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (wcscmp(fd.cFileName, L".") && wcscmp(fd.cFileName, L"..") && !(fd.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN)) ++n;
            } while (n < 100000 && FindNextFileW(h, &fd));
            FindClose(h);
        }
        out.info = std::to_wstring(n) + (n == 1 ? mc::T(L" item", L" item") : mc::T(L" item", L" items"));
        if (!when.empty()) out.info += L"  ·  " + when;
        apps::LoadIcon(path, 256, out.px);
        return true;
    }
    const ULONGLONG bytes = (static_cast<ULONGLONG>(fa.nFileSizeHigh) << 32) | fa.nFileSizeLow;
    out.info = SizeText(bytes);
    if (!when.empty()) out.info += L"  ·  " + when;
    wchar_t app[256] = {};
    DWORD n = 256;
    const wchar_t* ext = PathFindExtensionW(path.c_str());
    if (ext && *ext && SUCCEEDED(AssocQueryStringW(ASSOCF_INIT_IGNOREUNKNOWN, ASSOCSTR_FRIENDLYAPPNAME, ext, nullptr, app, &n))) out.openWith = app;
    if (IsPicture(path) && DecodePicture(path, maxPx, out)) {
        out.kind = Preview::Image;
        out.info = std::to_wstring(out.imgW) + L" × " + std::to_wstring(out.imgH) + L"  ·  " + out.info;
        return true;
    }
    const bool textName = IsTextName(path);
    if ((textName || bytes < 512 * 1024) && !IsPicture(path) && ReadText(path, out, !textName) &&
        (textName || (!out.lines.empty() && !HasExt(path, {L"exe", L"dll", L"zip", L"7z", L"rar", L"pdf", L"docx", L"xlsx", L"pptx", L"lnk"})))) {
        out.kind = Preview::Text;
        return true;
    }
    out.lines.clear();
    // Windows' own previewers draw PDFs, videos and documents as thumbnails.
    if (ShellPicture(path, std::min(maxPx, 768), static_cast<SIIGBF>(SIIGBF_THUMBNAILONLY | SIIGBF_BIGGERSIZEOK), out.px)) {
        out.kind = Preview::Thumb;
        return true;
    }
    out.kind = Preview::Icon;
    if (!apps::LoadIcon(path, 256, out.px)) ShellPicture(path, 256, SIIGBF_ICONONLY, out.px);
    return true;
}

bool ExplorerFocused(HWND fg) {
    if (!fg) return false;
    wchar_t cls[64] = {};
    GetClassNameW(fg, cls, 64);
    if (wcscmp(cls, L"CabinetWClass") && wcscmp(cls, L"ExploreWClass") && wcscmp(cls, L"Progman") && wcscmp(cls, L"WorkerW")) return false;
    GUITHREADINFO gti = {sizeof(gti)};
    if (!GetGUIThreadInfo(GetWindowThreadProcessId(fg, nullptr), &gti) || !gti.hwndFocus) return false;
    if (gti.flags & (GUI_INMENUMODE | GUI_POPUPMENUMODE)) return false;
    GetClassNameW(gti.hwndFocus, cls, 64);
    return !wcscmp(cls, L"DirectUIHWND") || !wcscmp(cls, L"SysListView32");
}

std::wstring SelectedInExplorer(HWND fg) {
    ComPtr<IShellWindows> windows;
    if (FAILED(CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&windows)))) return L"";
    wchar_t cls[64] = {};
    GetClassNameW(fg, cls, 64);
    const bool desktop = !wcscmp(cls, L"Progman") || !wcscmp(cls, L"WorkerW");
    std::vector<ComPtr<IShellBrowser>> browsers;
    if (desktop) {
        VARIANT loc = {}, empty = {};
        loc.vt = VT_I4;
        loc.lVal = CSIDL_DESKTOP;
        long hw = 0;
        ComPtr<IDispatch> disp;
        ComPtr<IShellBrowser> b;
        if (windows->FindWindowSW(&loc, &empty, SWC_DESKTOP, &hw, SWFO_NEEDDISPATCH, &disp) == S_OK && disp &&
            SUCCEEDED(IUnknown_QueryService(disp.Get(), SID_STopLevelBrowser, IID_PPV_ARGS(&b))))
            browsers.push_back(b);
    } else {
        long n = 0;
        windows->get_Count(&n);
        for (long i = 0; i < n; ++i) {
            VARIANT v = {};
            v.vt = VT_I4;
            v.lVal = i;
            ComPtr<IDispatch> disp;
            ComPtr<IWebBrowserApp> app;
            if (FAILED(windows->Item(v, &disp)) || !disp || FAILED(disp.As(&app))) continue;
            SHANDLE_PTR h = 0;
            if (FAILED(app->get_HWND(&h)) || reinterpret_cast<HWND>(h) != fg) continue;
            ComPtr<IShellBrowser> b;
            if (SUCCEEDED(IUnknown_QueryService(app.Get(), SID_STopLevelBrowser, IID_PPV_ARGS(&b)))) browsers.push_back(b);
        }
    }
    for (auto& b : browsers) {
        ComPtr<IShellView> view;
        if (FAILED(b->QueryActiveShellView(&view)) || !view) continue;
        // Windows 11 tabs share one window; only the tab in front has its view showing.
        HWND vh = nullptr;
        if (browsers.size() > 1 && SUCCEEDED(view->GetWindow(&vh)) && vh && !IsWindowVisible(vh)) continue;
        ComPtr<IFolderView2> fv;
        ComPtr<IShellItemArray> sel;
        ComPtr<IShellItem> item;
        if (FAILED(view.As(&fv)) || FAILED(fv->GetSelection(FALSE, &sel)) || !sel || FAILED(sel->GetItemAt(0, &item))) continue;
        PWSTR p = nullptr;
        std::wstring out;
        if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &p)) && p) out = p;
        if (p) CoTaskMemFree(p);
        if (!out.empty()) return out;
    }
    return L"";
}
} // namespace ql

// ---- the window --------------------------------------------------------------------------------

namespace {
const float kM = 34, kBar = 44;
const UINT kMsgLoaded = WM_APP + 0x3D0;
const UINT_PTR kTimerFollow = 1;
} // namespace

QuickLook::~QuickLook() { switcher::SetQuickLookTarget(nullptr); }

bool QuickLook::Create() {
    if (!CreateWindowFor(L"MacClone.QuickLook", WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, WS_POPUP, nullptr, L"MacClone Quick Look"))
        return false;
    return switcher::SetQuickLookTarget(hwnd_);
}

void QuickLook::Toggle() {
    if (IsOpen()) {
        Close();
        return;
    }
    HWND fg = GetForegroundWindow();
    const std::wstring path = ql::SelectedInExplorer(fg);
    if (path.empty()) return;
    explorer_ = fg;
    Open(path);
}

void QuickLook::Open(const std::wstring& path) {
    const uint64_t gen = ++gen_;
    HWND target = hwnd_;
    std::thread([gen, path, target] {
        const HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        auto* p = new ql::Preview;
        ql::Load(path, 1800, *p);
        if (!PostMessageW(target, kMsgLoaded, static_cast<WPARAM>(gen), reinterpret_cast<LPARAM>(p))) delete p;
        if (SUCCEEDED(co)) CoUninitialize();
    }).detach();
}

bool QuickLook::OpenNowForTest(const std::wstring& path) {
    ql::Preview p;
    if (!ql::Load(path, 1800, p)) return false;
    ++gen_;
    Present(std::move(p));
    return true;
}

void QuickLook::Close() {
    KillTimer(hwnd_, kTimerFollow);
    ++gen_; // a preview still loading is thrown away
    switcher::SetQuickLookOpen(false);
    if (!IsOpen()) return;
    const bool reduce = App::Get().Cfg().reduceMotion;
    AnimateClose(reduce ? 1.0f : 0.94f, reduce ? 0.1f : 0.16f);
}

void QuickLook::Follow() {
    if (IsOpen()) SetTimer(hwnd_, kTimerFollow, 110, nullptr);
}

void QuickLook::ForegroundChanged(HWND h) {
    if (IsOpen() && h != explorer_) Close();
}

void QuickLook::Place() {
    scale_ = App::Get().MonitorScale();
    const RECT mon = App::Get().MonitorRect();
    const float W = (mon.right - mon.left) / scale_, H = (mon.bottom - mon.top) / scale_;
    const float maxW = W * 0.72f, maxH = H * 0.8f - kBar;
    switch (pv_.kind) {
    case ql::Preview::Image: {
        float iw = static_cast<float>(pv_.imgW), ih = static_cast<float>(pv_.imgH);
        // Small pictures grow a little so they're easy to see; none goes past the screen.
        const float grow = std::min(2.0f, std::max(1.0f, 360.0f / std::max(iw, ih)));
        float k = std::min({maxW / iw, maxH / ih, grow});
        pw_ = std::max(300.0f, iw * k);
        ph_ = ih * k + kBar;
        break;
    }
    case ql::Preview::Text:
        pw_ = std::min(maxW, 860.0f);
        ph_ = std::min(maxH + kBar, 660.0f);
        break;
    default:
        pw_ = 560;
        ph_ = 420;
        break;
    }
    const int w = static_cast<int>(std::ceil((pw_ + 2 * kM) * scale_)), h = static_cast<int>(std::ceil((ph_ + 2 * kM) * scale_));
    SetBounds(mon.left + ((mon.right - mon.left) - w) / 2, mon.top + ((mon.bottom - mon.top) - h) / 2, w, h);
    UpdateScale();
    UseGlassRegion();
}

void QuickLook::Present(ql::Preview&& p) {
    const bool was = IsOpen();
    pv_ = std::move(p);
    bmp_.Reset();
    bmpBrush_.Reset();
    scroll_ = 0;
    textState_ = kTextIdle;
    Place();
    switcher::SetQuickLookOpen(true);
    if (!was) {
        Show(true, false);
        const bool reduce = App::Get().Cfg().reduceMotion;
        AnimateOpen(reduce ? 1.0f : 0.9f, Dw() * scale_ / 2, Dh() * scale_ / 2, reduce ? 0.12f : 0.24f);
    }
    Repaint();
}

void QuickLook::OnHidden() {
    switcher::SetQuickLookOpen(false);
    pv_ = ql::Preview{}; // a big picture isn't kept once the window is gone
    bmp_.Reset();
    bmpBrush_.Reset();
}

void QuickLook::DropCaches() {
    cache_ = glass::Cache();
    bmp_.Reset();
    bmpBrush_.Reset();
    mono_.Reset();
}

void QuickLook::OnTextRead(const ocr::Result& r) {
    if (textState_ != kTextReading) return; // another picture is shown by now
    textAt_ = mc::Now();
    if (!r.ok) {
        textState_ = kTextFailed;
        App::Get().Toast(L"Live Text", r.error);
    } else if (r.text.empty()) {
        textState_ = kTextNone;
    } else {
        textState_ = mc::CopyToClipboard(Hwnd(), r.text) ? kTextCopied : kTextFailed;
    }
    Repaint();
}

bool QuickLook::ExtraAnimating() {
    // Keep drawing while a "Copied" label waits to turn back into "Copy Text".
    return textState_ >= kTextCopied && mc::Now() - textAt_ < 2.6;
}

void QuickLook::OnClick(int id) {
    if (id == kIdCopyText && textState_ != kTextReading && pv_.kind == ql::Preview::Image && !pv_.px.Empty()) {
        textState_ = kTextReading;
        ocr::ReadAsync(pv_.px, App::Get().Hwnd(), WM_MC_OCR, ocr::kTagQuickLook);
        Repaint();
        return;
    }
    if (id == kIdClose) Close();
    if (id == kIdOpen && !pv_.path.empty()) {
        apps::OpenAsync(pv_.path);
        Close();
    }
}

void QuickLook::OnWheel(float notches) {
    if (pv_.kind != ql::Preview::Text) return;
    const float lineH = 18.5f, view = ph_ - kBar - 24;
    const float maxScroll = std::max(0.0f, pv_.lines.size() * lineH + (pv_.more ? lineH * 2 : 0) - view);
    scroll_ = mc::Clamp(scroll_ - notches * lineH * 3, 0, maxScroll);
    Repaint();
}

void QuickLook::DrawUI(ID2D1DeviceContext* dc) {
    const auto& th = Th();
    const D2D1_RECT_F panel = D2D1::RectF(kM, kM, kM + pw_, kM + ph_);
    DrawGlass(dc, cache_, panel, 14, true, 0.08f);
    HitArea(kIdBody, panel);
    // Title bar: close, the name, and "Open with".
    const D2D1_RECT_F bar = D2D1::RectF(panel.left, panel.top, panel.right, panel.top + kBar);
    const D2D1_RECT_F xr = D2D1::RectF(bar.left + 12, bar.top + 11, bar.left + 34, bar.top + 33);
    const bool xh = HitArea(kIdClose, xr);
    FillCircle(dc, (xr.left + xr.right) / 2, (xr.top + xr.bottom) / 2, 11, Alpha(th.text, xh ? 0.18f : 0.08f));
    GClose(dc, Inset(xr, 6, 6), th.text2);
    float right = bar.right - 12;
    if (!pv_.openWith.empty() || pv_.kind == ql::Preview::Folder) {
        const std::wstring label = pv_.kind == ql::Preview::Folder ? std::wstring(mc::T(L"Buka", L"Open"))
                                                                    : std::wstring(mc::T(L"Buka dengan ", L"Open with ")) + pv_.openWith;
        const float lw = std::min(260.0f, Measure(label, 12.5f, DWRITE_FONT_WEIGHT_MEDIUM).width + 24);
        const D2D1_RECT_F br = D2D1::RectF(right - lw, bar.top + 9, right, bar.top + 35);
        const bool bh = HitArea(kIdOpen, br);
        FillRR(dc, br, 13, Alpha(th.text, bh ? 0.16f : 0.09f));
        Text(dc, label, Inset(br, 10, 0), 12.5f, th.text, kCenter, DWRITE_FONT_WEIGHT_MEDIUM);
        right = br.left - 10;
    }
    if (pv_.kind == ql::Preview::Image && ocr::Available()) {
        if (textState_ >= kTextCopied && FrameTime() - textAt_ > 2.5) textState_ = kTextIdle;
        static const wchar_t* const kLabels[][2] = {{L"Salin Teks", L"Copy Text"},
                                                    {L"Membaca\u2026", L"Reading\u2026"},
                                                    {L"Tersalin", L"Copied"},
                                                    {L"Tidak Ada Teks", L"No Text"},
                                                    {L"Gagal Membaca", L"Couldn't Read"}};
        const std::wstring label = mc::T(kLabels[textState_][0], kLabels[textState_][1]);
        const float lw = Measure(label, 12.5f, DWRITE_FONT_WEIGHT_MEDIUM).width + 24;
        const D2D1_RECT_F br = D2D1::RectF(right - lw, bar.top + 9, right, bar.top + 35);
        const bool bh = HitArea(kIdCopyText, br);
        const bool done = textState_ == kTextCopied;
        FillRR(dc, br, 13, done ? th.accent : Alpha(th.text, bh ? 0.16f : 0.09f));
        Text(dc, label, Inset(br, 10, 0), 12.5f, done ? th.onAccent : th.text, kCenter, DWRITE_FONT_WEIGHT_MEDIUM);
        right = br.left - 10;
    }
    const float nameL = xr.right + 12, half = std::max(0.0f, std::min((bar.left + bar.right) / 2 - nameL, right - (bar.left + bar.right) / 2));
    Text(dc, pv_.name, D2D1::RectF((bar.left + bar.right) / 2 - half, bar.top, (bar.left + bar.right) / 2 + half, bar.bottom), 13.5f, th.text,
         kCenter, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    const D2D1_RECT_F body = D2D1::RectF(panel.left, bar.bottom, panel.right, panel.bottom);

    if (!pv_.px.Empty() && (!bmp_ || bmpGen_ != Gfx::Get().Generation())) {
        bmp_ = Gfx::Get().MakeBitmap(pv_.px);
        bmpBrush_.Reset();
        bmpGen_ = Gfx::Get().Generation();
    }
    switch (pv_.kind) {
    case ql::Preview::Image: {
        if (!bmp_) break;
        // The picture fills the body, its lower corners rounded with the window's. Drawn as a square
        // part plus a rounded strip, each filled with the picture, which needs no layer.
        const float rad = 14.0f;
        auto fillBody = [&](ID2D1Brush* br) {
            dc->FillRectangle(D2D1::RectF(body.left, body.top, body.right, body.bottom - rad), br);
            dc->PushAxisAlignedClip(D2D1::RectF(body.left, body.bottom - rad, body.right, body.bottom), D2D1_ANTIALIAS_MODE_ALIASED);
            dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(body.left, body.bottom - 2 * rad - 1, body.right, body.bottom), rad, rad), br);
            dc->PopAxisAlignedClip();
        };
        const float iw = static_cast<float>(pv_.imgW), ih = static_cast<float>(pv_.imgH);
        const float k = std::min((body.right - body.left) / iw, (body.bottom - body.top) / ih);
        const float cx = (body.left + body.right) / 2, cy = (body.top + body.bottom) / 2;
        const D2D1_RECT_F ir = D2D1::RectF(cx - iw * k / 2, cy - ih * k / 2, cx + iw * k / 2, cy + ih * k / 2);
        // Checks behind see-through pictures, like the Mac's.
        fillBody(Gfx::Get().Brush(th.dark ? Rgba(40, 40, 44) : Rgba(250, 250, 250)));
        if (!bmpBrush_ || bmpBrushFor_ != bmp_.Get()) {
            bmpBrush_.Reset();
            const D2D1_BITMAP_BRUSH_PROPERTIES1 bp =
                D2D1::BitmapBrushProperties1(D2D1_EXTEND_MODE_CLAMP, D2D1_EXTEND_MODE_CLAMP, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
            dc->CreateBitmapBrush(bmp_.Get(), bp, D2D1::BrushProperties(), &bmpBrush_);
            bmpBrushFor_ = bmp_.Get();
        }
        if (bmpBrush_) {
            const D2D1_SIZE_F bs = bmp_->GetSize();
            bmpBrush_->SetTransform(D2D1::Matrix3x2F::Scale((ir.right - ir.left) / bs.width, (ir.bottom - ir.top) / bs.height) *
                                    D2D1::Matrix3x2F::Translation(ir.left, ir.top));
            dc->PushAxisAlignedClip(ir, D2D1_ANTIALIAS_MODE_ALIASED);
            fillBody(bmpBrush_.Get());
            dc->PopAxisAlignedClip();
        }
        break;
    }
    case ql::Preview::Text: {
        if (!mono_) {
            const wchar_t* fams[3] = {L"Cascadia Mono", L"Consolas", L"Courier New"};
            for (const wchar_t* f : fams) {
                ComPtr<IDWriteFontCollection> sys;
                Gfx::Get().DWrite()->GetSystemFontCollection(&sys);
                UINT32 idx = 0;
                BOOL exists = FALSE;
                if (sys) sys->FindFamilyName(f, &idx, &exists);
                if (!exists && f != fams[2]) continue;
                Gfx::Get().DWrite()->CreateTextFormat(f, nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                                      13.0f, L"", &mono_);
                break;
            }
            if (mono_) mono_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }
        const D2D1_RECT_F area = D2D1::RectF(body.left + 18, body.top + 10, body.right - 14, body.bottom - 12);
        dc->FillRectangle(D2D1::RectF(body.left, body.top, body.right, body.top + 1), Gfx::Get().Brush(th.separator));
        dc->PushAxisAlignedClip(area, D2D1_ANTIALIAS_MODE_ALIASED);
        const float lineH = 18.5f;
        const int first = std::max(0, static_cast<int>(scroll_ / lineH));
        auto* brush = Gfx::Get().Brush(th.text);
        for (int i = first; i < static_cast<int>(pv_.lines.size()); ++i) {
            const float y = area.top + i * lineH - scroll_;
            if (y > area.bottom) break;
            if (!pv_.lines[i].empty() && mono_)
                dc->DrawText(pv_.lines[i].c_str(), static_cast<UINT32>(pv_.lines[i].size()), mono_.Get(),
                             D2D1::RectF(area.left, y, area.right + 4000, y + lineH), brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
        if (pv_.more) {
            const float y = area.top + pv_.lines.size() * lineH - scroll_ + 6;
            if (y < area.bottom)
                Text(dc, mc::T(L"… buka file untuk lihat semuanya", L"… open the file to see the rest"), D2D1::RectF(area.left, y, area.right, y + lineH),
                     12.0f, th.text3);
        }
        dc->PopAxisAlignedClip();
        break;
    }
    default: {
        // A big thumbnail or icon, the name and what it is.
        const float boxH = (body.bottom - body.top) - 110;
        const D2D1_RECT_F box = D2D1::RectF(body.left + 40, body.top + 22, body.right - 40, body.top + 22 + boxH);
        if (bmp_) {
            const float iw = static_cast<float>(pv_.px.w), ih = static_cast<float>(pv_.px.h);
            const float lim = pv_.kind == ql::Preview::Thumb ? 1e6f : 1.0f; // icons stay at their own size
            const float k = std::min({(box.right - box.left) / iw, (box.bottom - box.top) / ih, lim});
            const float cx = (box.left + box.right) / 2, cy = (box.top + box.bottom) / 2;
            const D2D1_RECT_F ir = D2D1::RectF(cx - iw * k / 2, cy - ih * k / 2, cx + iw * k / 2, cy + ih * k / 2);
            if (pv_.kind == ql::Preview::Thumb) FillRR(dc, Inset(ir, -1, -1), 6, Alpha(th.text, 0.1f));
            dc->DrawBitmap(bmp_.Get(), ir, 1.0f, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
        }
        Text(dc, pv_.name, D2D1::RectF(body.left + 24, box.bottom + 14, body.right - 24, box.bottom + 40), 16.0f, th.text, kCenter,
             DWRITE_FONT_WEIGHT_SEMI_BOLD);
        Text(dc, pv_.type, D2D1::RectF(body.left + 24, box.bottom + 42, body.right - 24, box.bottom + 60), 12.5f, th.text2, kCenter);
        Text(dc, pv_.info, D2D1::RectF(body.left + 24, box.bottom + 60, body.right - 24, box.bottom + 78), 12.5f, th.text3, kCenter);
        break;
    }
    }
}

LRESULT QuickLook::HandleMore(UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case kMsgLoaded: {
        std::unique_ptr<ql::Preview> p(reinterpret_cast<ql::Preview*>(l));
        if (static_cast<uint64_t>(w) == gen_ && p->kind != ql::Preview::None) Present(std::move(*p));
        return 0;
    }
    case WM_TIMER:
        if (w == kTimerFollow) {
            KillTimer(hwnd_, kTimerFollow);
            if (!IsOpen()) return 0;
            const std::wstring path = ql::SelectedInExplorer(explorer_);
            if (path.empty()) Close();
            else if (path != pv_.path) Open(path);
            return 0;
        }
        break;
    case switcher::kMsgQuickLook: Toggle(); return 0;
    case switcher::kMsgQuickLookClose: Close(); return 0;
    case switcher::kMsgQuickLookNav: Follow(); return 0;
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    }
    return ImmSurface::HandleMore(m, w, l);
}
