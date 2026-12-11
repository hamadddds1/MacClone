#include "clip.h"
#include "app.h"
#include "shot.h"

#include <shlobj.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <wincodec.h>

#include <algorithm>
#include <cmath>

using namespace ui;

namespace clip {

std::wstring Item::Line() const {
    if (kind == Image) return mc::T(L"Gambar ", L"Image ") + std::to_wstring(w) + L" × " + std::to_wstring(h);
    std::wstring out;
    out.reserve(std::min<size_t>(text.size(), 220));
    bool space = false;
    for (wchar_t c : text) {
        if (out.size() >= 200) break;
        if (c == L'\r' || c == L'\n' || c == L'\t' || c == L' ') {
            space = !out.empty();
            continue;
        }
        if (c < 32) continue;
        if (space) out += kind == Files ? L", " : L" ";
        space = false;
        out += c;
    }
    if (kind == Files) {
        // Just the names: "report.pdf, photo.jpg".
        std::wstring names;
        size_t start = 0;
        while (start <= text.size()) {
            size_t end = text.find(L'\n', start);
            if (end == std::wstring::npos) end = text.size();
            const std::wstring p = text.substr(start, end - start);
            if (!p.empty()) {
                if (!names.empty()) names += L", ";
                names += p.substr(p.find_last_of(L"\\/") == std::wstring::npos ? 0 : p.find_last_of(L"\\/") + 1);
            }
            start = end + 1;
            if (names.size() > 200) break;
        }
        return names;
    }
    return out;
}

uint64_t Hash(const void* p, size_t n, uint64_t h) {
    const auto* b = static_cast<const uint8_t*>(p);
    for (size_t i = 0; i < n; ++i) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}

void History::Add(Item it) {
    for (size_t i = 0; i < items_.size(); ++i)
        if (items_[i].kind == it.kind && items_[i].hash == it.hash) {
            it.pinned = items_[i].pinned;
            if (it.kind == Item::Image && it.png.empty()) it.png = std::move(items_[i].png);
            items_.erase(items_.begin() + i);
            break;
        }
    items_.insert(items_.begin(), std::move(it));
    // Over the limits: the oldest unpinned items go first.
    size_t kept = 0, images = 0;
    for (size_t i = 0; i < items_.size();) {
        Item& x = items_[i];
        if (!x.pinned) {
            ++kept;
            if (x.kind == Item::Image) ++images;
            if (kept > kMax || (x.kind == Item::Image && images > kMaxImages)) {
                items_.erase(items_.begin() + i);
                continue;
            }
        }
        ++i;
    }
}

void History::Remove(size_t i) {
    if (i < items_.size()) items_.erase(items_.begin() + i);
}

void History::TogglePin(size_t i) {
    if (i < items_.size()) items_[i].pinned = !items_[i].pinned;
}

void History::Clear() {
    items_.erase(std::remove_if(items_.begin(), items_.end(), [](const Item& x) { return !x.pinned; }), items_.end());
}

std::vector<size_t> History::Filter(const std::wstring& query) const {
    std::vector<std::wstring> words;
    for (size_t s = 0; s < query.size();) {
        size_t e = query.find(L' ', s);
        if (e == std::wstring::npos) e = query.size();
        if (e > s) words.push_back(query.substr(s, e - s));
        s = e + 1;
    }
    std::vector<size_t> out;
    for (size_t i = 0; i < items_.size(); ++i) {
        const std::wstring hay = items_[i].kind == Item::Image ? items_[i].Line() : items_[i].text;
        bool all = true;
        for (const auto& w : words)
            if (!mc::ContainsI(hay, w)) {
                all = false;
                break;
            }
        if (all) out.push_back(i);
    }
    return out;
}

bool IsPrivate() {
    static const UINT exclude = RegisterClipboardFormatW(L"ExcludeClipboardContentFromMonitorProcessing");
    static const UINT ignore = RegisterClipboardFormatW(L"Clipboard Viewer Ignore");
    static const UINT history = RegisterClipboardFormatW(L"CanIncludeInClipboardHistory");
    if (IsClipboardFormatAvailable(exclude) || IsClipboardFormatAvailable(ignore)) return true;
    if (!IsClipboardFormatAvailable(history)) return false;
    bool priv = false;
    if (HANDLE h = GetClipboardData(history))
        if (const DWORD* v = static_cast<const DWORD*>(GlobalLock(h))) {
            if (GlobalSize(h) >= sizeof(DWORD)) priv = *v == 0;
            GlobalUnlock(h);
        }
    return priv;
}

IconPixels Shrink(const IconPixels& px, int maxSide) {
    if (px.Empty()) return px;
    const float k = std::min(1.0f, static_cast<float>(maxSide) / std::max(px.w, px.h));
    if (k >= 1.0f) return px;
    IconPixels out;
    out.w = std::max(1, static_cast<int>(px.w * k));
    out.h = std::max(1, static_cast<int>(px.h * k));
    out.px.resize(static_cast<size_t>(out.w) * out.h * 4);
    // Box filter: each new pixel is the average of the source pixels it covers.
    for (int y = 0; y < out.h; ++y) {
        const int y0 = y * px.h / out.h, y1 = std::max(y0 + 1, (y + 1) * px.h / out.h);
        for (int x = 0; x < out.w; ++x) {
            const int x0 = x * px.w / out.w, x1 = std::max(x0 + 1, (x + 1) * px.w / out.w);
            uint32_t s[4] = {};
            for (int yy = y0; yy < y1; ++yy)
                for (int xx = x0; xx < x1; ++xx) {
                    const uint8_t* q = &px.px[(static_cast<size_t>(yy) * px.w + xx) * 4];
                    for (int c = 0; c < 4; ++c) s[c] += q[c];
                }
            const uint32_t n = static_cast<uint32_t>((y1 - y0) * (x1 - x0));
            uint8_t* d = &out.px[(static_cast<size_t>(y) * out.w + x) * 4];
            for (int c = 0; c < 4; ++c) d[c] = static_cast<uint8_t>(s[c] / n);
        }
    }
    return out;
}

bool EncodePng(const IconPixels& px, std::vector<uint8_t>& out) {
    out.clear();
    if (px.Empty()) return false;
    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))) return false;
    ComPtr<IStream> mem;
    mem.Attach(SHCreateMemStream(nullptr, 0));
    if (!mem) return false;
    ComPtr<IWICBitmapEncoder> enc;
    ComPtr<IWICBitmapFrameEncode> frame;
    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
    bool ok = SUCCEEDED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) &&
              SUCCEEDED(enc->Initialize(mem.Get(), WICBitmapEncoderNoCache)) && SUCCEEDED(enc->CreateNewFrame(&frame, nullptr)) &&
              SUCCEEDED(frame->Initialize(nullptr)) && SUCCEEDED(frame->SetSize(px.w, px.h)) && SUCCEEDED(frame->SetPixelFormat(&fmt));
    if (ok && IsEqualGUID(fmt, GUID_WICPixelFormat32bppBGRA)) {
        ok = SUCCEEDED(frame->WritePixels(px.h, px.w * 4, static_cast<UINT>(px.px.size()), const_cast<BYTE*>(px.px.data())));
    } else if (ok) {
        ComPtr<IWICBitmap> src;
        ComPtr<IWICFormatConverter> conv;
        ok = SUCCEEDED(wic->CreateBitmapFromMemory(px.w, px.h, GUID_WICPixelFormat32bppBGRA, px.w * 4, static_cast<UINT>(px.px.size()),
                                                   const_cast<BYTE*>(px.px.data()), &src)) &&
             SUCCEEDED(wic->CreateFormatConverter(&conv)) &&
             SUCCEEDED(conv->Initialize(src.Get(), fmt, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)) &&
             SUCCEEDED(frame->WriteSource(conv.Get(), nullptr));
    }
    if (ok) ok = SUCCEEDED(frame->Commit()) && SUCCEEDED(enc->Commit());
    if (!ok) return false;
    STATSTG st = {};
    if (FAILED(mem->Stat(&st, STATFLAG_NONAME))) return false;
    out.resize(static_cast<size_t>(st.cbSize.QuadPart));
    LARGE_INTEGER zero = {};
    mem->Seek(zero, STREAM_SEEK_SET, nullptr);
    ULONG got = 0;
    return SUCCEEDED(mem->Read(out.data(), static_cast<ULONG>(out.size()), &got)) && got == out.size();
}

bool DecodePng(const std::vector<uint8_t>& png, IconPixels& out) {
    if (png.empty()) return false;
    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))) return false;
    ComPtr<IStream> mem;
    mem.Attach(SHCreateMemStream(png.data(), static_cast<UINT>(png.size())));
    ComPtr<IWICBitmapDecoder> dec;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICFormatConverter> conv;
    UINT w = 0, h = 0;
    if (!mem || FAILED(wic->CreateDecoderFromStream(mem.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &dec)) ||
        FAILED(dec->GetFrame(0, &frame)) || FAILED(frame->GetSize(&w, &h)) || FAILED(wic->CreateFormatConverter(&conv)) ||
        FAILED(conv->Initialize(frame.Get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)))
        return false;
    out.w = static_cast<int>(w);
    out.h = static_cast<int>(h);
    out.px.resize(static_cast<size_t>(w) * h * 4);
    return SUCCEEDED(conv->CopyPixels(nullptr, w * 4, static_cast<UINT>(out.px.size()), out.px.data()));
}

bool Read(HWND owner, Item& out) {
    // Text and files are read under one open; pictures use the screenshot reader.
    bool open = false;
    for (int i = 0; i < 10 && !(open = OpenClipboard(owner)); ++i) Sleep(15);
    if (!open) return false;
    if (IsPrivate()) {
        CloseClipboard();
        return false;
    }
    bool got = false;
    if (HANDLE h = GetClipboardData(CF_HDROP)) {
        auto drop = static_cast<HDROP>(GlobalLock(h));
        if (drop) {
            const UINT n = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
            for (UINT i = 0; i < n && i < 200; ++i) {
                wchar_t p[MAX_PATH * 2];
                if (DragQueryFileW(drop, i, p, MAX_PATH * 2)) {
                    if (!out.text.empty()) out.text += L'\n';
                    out.text += p;
                }
            }
            GlobalUnlock(h);
            out.kind = Item::Files;
            got = !out.text.empty();
        }
    }
    if (!got && IsClipboardFormatAvailable(CF_UNICODETEXT))
        if (HANDLE h = GetClipboardData(CF_UNICODETEXT))
            if (const wchar_t* t = static_cast<const wchar_t*>(GlobalLock(h))) {
                const size_t cap = GlobalSize(h) / sizeof(wchar_t);
                size_t n = 0;
                while (n < cap && t[n]) ++n;
                out.text.assign(t, std::min<size_t>(n, 100000)); // a huge paste keeps its first 100,000 characters
                GlobalUnlock(h);
                out.kind = Item::Text;
                got = out.text.find_first_not_of(L" \t\r\n") != std::wstring::npos;
            }
    CloseClipboard();
    if (got) {
        out.hash = Hash(out.text.data(), out.text.size() * sizeof(wchar_t));
        return true;
    }
    IconPixels px;
    if (!shot::ClipboardImage(owner, px) || px.w * static_cast<int64_t>(px.h) > 40000000) return false;
    out.kind = Item::Image;
    out.w = px.w;
    out.h = px.h;
    out.hash = Hash(px.px.data(), px.px.size());
    out.thumb = Shrink(px, 96);
    return EncodePng(px, out.png);
}

bool Write(HWND owner, const Item& it) {
    if (it.kind == Item::Text) return mc::CopyToClipboard(owner, it.text);
    bool open = false;
    for (int i = 0; i < 10 && !(open = OpenClipboard(owner)); ++i) Sleep(15);
    if (!open) return false;
    EmptyClipboard();
    bool ok = false;
    if (it.kind == Item::Files) {
        // DROPFILES followed by the paths, each ending in a zero, and one more zero at the end.
        std::wstring list;
        size_t s = 0;
        while (s <= it.text.size()) {
            size_t e = it.text.find(L'\n', s);
            if (e == std::wstring::npos) e = it.text.size();
            if (e > s) list += it.text.substr(s, e - s) + L'\0';
            s = e + 1;
        }
        list += L'\0';
        const size_t bytes = sizeof(DROPFILES) + list.size() * sizeof(wchar_t);
        if (HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, bytes)) {
            auto* df = static_cast<DROPFILES*>(GlobalLock(g));
            df->pFiles = sizeof(DROPFILES);
            df->fWide = TRUE;
            memcpy(reinterpret_cast<uint8_t*>(df) + sizeof(DROPFILES), list.data(), list.size() * sizeof(wchar_t));
            GlobalUnlock(g);
            ok = SetClipboardData(CF_HDROP, g) != nullptr;
            if (!ok) GlobalFree(g);
        }
    } else {
        IconPixels px;
        if (DecodePng(it.png, px)) {
            // As a bitmap for every app, and as PNG for the apps that keep transparency and quality.
            BITMAPINFOHEADER bh = {sizeof(BITMAPINFOHEADER), px.w, -px.h, 1, 32, BI_RGB};
            const size_t bytes = sizeof(bh) + px.px.size();
            if (HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
                uint8_t* p = static_cast<uint8_t*>(GlobalLock(g));
                memcpy(p, &bh, sizeof(bh));
                memcpy(p + sizeof(bh), px.px.data(), px.px.size());
                GlobalUnlock(g);
                ok = SetClipboardData(CF_DIB, g) != nullptr;
                if (!ok) GlobalFree(g);
            }
            static const UINT pngFmt = RegisterClipboardFormatW(L"PNG");
            if (HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, it.png.size())) {
                memcpy(GlobalLock(g), it.png.data(), it.png.size());
                GlobalUnlock(g);
                if (!SetClipboardData(pngFmt, g)) GlobalFree(g);
            }
        }
    }
    CloseClipboard();
    return ok;
}

std::wstring Age(double s) {
    if (s < 60) return mc::T(L"baru", L"now");
    if (s < 3600) return std::to_wstring(static_cast<int>(s / 60)) + L"m";
    if (s < 86400) return std::to_wstring(static_cast<int>(s / 3600)) + mc::T(L"j", L"h");
    return std::to_wstring(static_cast<int>(s / 86400)) + mc::T(L"h", L"d");
}
} // namespace clip

// ---- The panel ----------------------------------------------------------------------------------

namespace {
const float kW = 600.0f;
const float kFieldH = 50.0f;
const float kRowH = 44.0f;
const int kRows = 8;
const float kShadow = 30.0f;
const float kFootH = 30.0f;
const UINT_PTR kCaretTimer = 11, kPasteTimer = 12;
enum : int { kField = 1, kClear = 2, kRow0 = 100 };
} // namespace

bool ClipPanel::Create() {
    if (!CreateWindowFor(L"MacClone.Clip", WS_EX_TOOLWINDOW | WS_EX_TOPMOST, WS_POPUP, nullptr, L"MacClone Clipboard"))
        return false;
    SetCloseOnDeactivate(true);
    ExcludeFromCapture(true); // copied passwords never end up in a screenshot
    return true;
}

void ClipPanel::OnClipboard() {
    if (writing_) return;
    clip::Item it;
    if (!clip::Read(hwnd_, it)) return;
    it.at = mc::Now();
    history_.Add(std::move(it));
    if (IsOpen()) {
        Refilter();
        Layout();
        Repaint();
    }
}

void ClipPanel::Refilter() {
    shown_ = history_.Filter(query_);
    sel_ = std::min(sel_, std::max(0, static_cast<int>(shown_.size()) - 1));
    Ensure();
}

void ClipPanel::Ensure() {
    if (sel_ < top_) top_ = sel_;
    if (sel_ >= top_ + kRows) top_ = sel_ - kRows + 1;
    top_ = std::max(0, std::min(top_, std::max(0, static_cast<int>(shown_.size()) - kRows)));
}

void ClipPanel::Layout() {
    const RECT m = App::Get().MonitorRect();
    UpdateScale();
    const int rows = std::max(1, std::min(kRows, static_cast<int>(shown_.size())));
    const float hd = kFieldH + 6 + rows * kRowH + 6 + kFootH + 2 * kShadow;
    const int w = static_cast<int>((kW + 2 * kShadow) * scale_), h = static_cast<int>(hd * scale_);
    const int x = m.left + ((m.right - m.left) - w) / 2;
    const int y = m.top + static_cast<int>((m.bottom - m.top) * 0.2f);
    SetBounds(x, y, w, h);
    UseGlassRegion();
}

void ClipPanel::Open() {
    HWND fg = GetForegroundWindow();
    // Remember the app to paste into (not MacClone's own windows).
    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    prev_ = pid == GetCurrentProcessId() ? nullptr : fg;
    query_.clear();
    sel_ = top_ = 0;
    Refilter();
    Layout();
    Show(true, true);
    SetForegroundWindow(hwnd_);
    SetFocus(hwnd_);
    caretOn_ = true;
    SetTimer(hwnd_, kCaretTimer, 530, nullptr);
    AnimateOpen(0.96f, W() / 2.0f, kShadow * scale_, 0.16f, -6.0f);
    Repaint();
}

void ClipPanel::Close() {
    KillTimer(hwnd_, kCaretTimer);
    if (menuMade_ && menu_.IsOpen()) menu_.Close();
    if (Visible() && !Closing()) AnimateClose(0.97f, 0.12f);
}

void ClipPanel::DropCaches() {
    cache_ = glass::Cache();
    thumbs_.clear();
}

void ClipPanel::Paste(size_t i, bool sendKeys) {
    if (i >= shown_.size()) return;
    const size_t at = shown_[i];
    clip::Item it = history_.Items()[at];
    writing_ = true;
    const bool ok = clip::Write(hwnd_, it);
    writing_ = false;
    if (ok) {
        // It moves to the top, as if just copied.
        it.at = mc::Now();
        history_.Add(std::move(it));
    }
    HWND target = prev_;
    Close();
    if (!ok) {
        App::Get().Toast(mc::T(L"Clipboard", L"Clipboard"), mc::T(L"Clipboard sedang dipakai app lain. Coba lagi.", L"Another app is holding the clipboard. Try again."));
        return;
    }
    if (!sendKeys) return;
    if (target && IsWindow(target)) {
        SetForegroundWindow(target);
        // Paste once the app is in front again.
        SetTimer(hwnd_, kPasteTimer, 90, nullptr);
    } else {
        App::Get().Toast(mc::T(L"Clipboard", L"Clipboard"), mc::T(L"Tersalin. Tekan Ctrl+V buat tempel.", L"Copied. Press Ctrl+V to paste."));
    }
}

LRESULT ClipPanel::HandleMore(UINT m, WPARAM w, LPARAM l) {
    if (m == WM_TIMER && w == kCaretTimer) {
        caretOn_ = !caretOn_;
        Repaint();
        return 0;
    }
    if (m == WM_TIMER && w == kPasteTimer) {
        KillTimer(hwnd_, kPasteTimer);
        // Ctrl+V, after letting go of any key still held (Win, Alt).
        INPUT in[8] = {};
        int n = 0;
        auto key = [&](WORD vk, bool up) {
            in[n].type = INPUT_KEYBOARD;
            in[n].ki.wVk = vk;
            in[n].ki.dwFlags = up ? KEYEVENTF_KEYUP : 0;
            ++n;
        };
        for (WORD vk : {VK_LWIN, VK_RWIN, VK_MENU})
            if (GetAsyncKeyState(vk) & 0x8000) key(vk, true);
        key(VK_CONTROL, false);
        key('V', false);
        key('V', true);
        key(VK_CONTROL, true);
        SendInput(n, in, sizeof(INPUT));
        return 0;
    }
    return Surface::Handle(m, w, l);
}

void ClipPanel::OnHover(int id) {
    if (id >= kRow0 && id - kRow0 < static_cast<int>(shown_.size())) {
        sel_ = id - kRow0;
        Repaint();
    }
}

void ClipPanel::OnClick(int id) {
    if (id == kClear) {
        history_.Clear();
        Refilter();
        Layout();
        Repaint();
        return;
    }
    if (id >= kRow0 && id - kRow0 < static_cast<int>(shown_.size())) Paste(static_cast<size_t>(id - kRow0));
}

void ClipPanel::OnRightClick(int id) {
    if (id < kRow0 || id - kRow0 >= static_cast<int>(shown_.size())) return;
    if (!menuMade_) menuMade_ = menu_.Create();
    if (!menuMade_) return;
    const int row = id - kRow0;
    sel_ = row;
    const size_t at = shown_[row];
    const bool pinned = history_.Items()[at].pinned;
    std::vector<MenuItem> items;
    items.push_back(MenuItem::Act(mc::T(L"Tempel", L"Paste"), [this, row] { Paste(static_cast<size_t>(row)); }));
    items.push_back(MenuItem::Act(mc::T(L"Salin", L"Copy"), [this, row] { Paste(static_cast<size_t>(row), false); }));
    items.push_back(MenuItem::Act(pinned ? mc::T(L"Lepas pin", L"Unpin") : mc::T(L"Pin di atas", L"Pin"), [this, at] {
        history_.TogglePin(at);
        Refilter();
        Repaint();
        SetForegroundWindow(hwnd_);
    }));
    items.push_back(MenuItem::Sep());
    items.push_back(MenuItem::Act(mc::T(L"Hapus", L"Delete"), [this, at] {
        history_.Remove(at);
        Refilter();
        Layout();
        Repaint();
        SetForegroundWindow(hwnd_);
    }));
    menu_.Open(std::move(items), ToScreen(MouseX(), MouseY()));
}

bool ClipPanel::OnKey(WPARAM vk) {
    const int n = static_cast<int>(shown_.size());
    switch (vk) {
    case VK_ESCAPE:
        if (!query_.empty()) {
            query_.clear();
            Refilter();
            Layout();
        } else {
            Close();
        }
        return true;
    case VK_RETURN:
        Paste(static_cast<size_t>(sel_));
        return true;
    case VK_DOWN:
        if (n) sel_ = (sel_ + 1) % n;
        Ensure();
        return true;
    case VK_UP:
        if (n) sel_ = (sel_ + n - 1) % n;
        Ensure();
        return true;
    case VK_NEXT:
        sel_ = std::min(n - 1, sel_ + kRows);
        Ensure();
        return true;
    case VK_PRIOR:
        sel_ = std::max(0, sel_ - kRows);
        Ensure();
        return true;
    case VK_DELETE:
        if (n && query_.empty()) {
            history_.Remove(shown_[sel_]);
            Refilter();
            Layout();
        }
        return true;
    }
    return false;
}

void ClipPanel::OnChar(wchar_t c) {
    if (c == 8) {
        if (!query_.empty()) query_.pop_back();
    } else if (c >= 32 && c != 127 && query_.size() < 100) {
        query_ += c;
    } else {
        return;
    }
    caretOn_ = true;
    sel_ = top_ = 0;
    Refilter();
    Layout();
    Repaint();
}

void ClipPanel::OnWheel(float notches) {
    const int n = static_cast<int>(shown_.size());
    top_ = std::max(0, std::min(top_ - static_cast<int>(std::round(notches * 3)), std::max(0, n - kRows)));
    sel_ = std::max(top_, std::min(sel_, top_ + kRows - 1));
    Repaint();
}

void ClipPanel::DrawUI(ID2D1DeviceContext* dc) {
    const auto& th = Th();
    const D2D1_RECT_F panel = D2D1::RectF(kShadow, kShadow, Dw() - kShadow, Dh() - kShadow);
    DrawGlass(dc, cache_, panel, 16.0f, true, 0.16f);
    // Search field.
    const D2D1_RECT_F field = D2D1::RectF(panel.left, panel.top, panel.right, panel.top + kFieldH);
    HitArea(kField, field);
    const float cy = (field.top + field.bottom) / 2;
    GSearch(dc, D2D1::RectF(field.left + 18, cy - 10, field.left + 38, cy + 10), th.text2);
    const D2D1_RECT_F tr = D2D1::RectF(field.left + 50, field.top, field.right - 16, field.bottom);
    if (query_.empty()) Text(dc, mc::T(L"Cari riwayat clipboard", L"Search clipboard history"), tr, 18.0f, th.text3);
    else Text(dc, query_, tr, 18.0f, th.text);
    if (caretOn_) {
        const float x = std::min(tr.right, tr.left + (query_.empty() ? 0 : Measure(query_ + L"​", 18.0f).width));
        dc->FillRectangle(D2D1::RectF(x + 1, cy - 11, x + 2.5f, cy + 11), Gfx::Get().Brush(th.accent));
    }
    dc->FillRectangle(D2D1::RectF(panel.left, field.bottom, panel.right, field.bottom + 1), Gfx::Get().Brush(th.separator));

    float y = field.bottom + 6;
    const double now = mc::Now();
    if (shown_.empty()) {
        const D2D1_RECT_F row = D2D1::RectF(panel.left + 6, y, panel.right - 6, y + kRowH);
        Text(dc,
             history_.Items().empty() ? mc::T(L"Belum ada yang disalin. Salin sesuatu, nanti muncul di sini.", L"Nothing copied yet. Copy something and it shows up here.")
                                      : mc::T(L"Tidak ada yang cocok", L"No matches"),
             row, 14.0f, th.text3, kCenter);
    }
    if (thumbGen_ != Gfx::Get().Generation()) {
        thumbs_.clear();
        thumbGen_ = Gfx::Get().Generation();
    }
    for (int i = top_; i < std::min(static_cast<int>(shown_.size()), top_ + kRows); ++i) {
        const clip::Item& it = history_.Items()[shown_[i]];
        const D2D1_RECT_F row = D2D1::RectF(panel.left + 6, y, panel.right - 6, y + kRowH);
        HitArea(kRow0 + i, row);
        const bool on = i == sel_;
        if (on) FillRR(dc, row, 9, th.accent);
        const D2D1_COLOR_F tc = on ? th.onAccent : th.text, sc = on ? Alpha(th.onAccent, 0.75f) : th.text3;
        const D2D1_RECT_F icon = D2D1::RectF(row.left + 8, row.top + 6, row.left + 40, row.bottom - 6);
        if (it.kind == clip::Item::Image) {
            auto& bmp = thumbs_[it.hash];
            if (!bmp && !it.thumb.Empty()) bmp = Gfx::Get().MakeBitmap(it.thumb);
            if (bmp) {
                const float k = std::min((icon.right - icon.left) / it.thumb.w, (icon.bottom - icon.top) / it.thumb.h);
                const float iw = it.thumb.w * k, ih = it.thumb.h * k;
                const float ix = (icon.left + icon.right - iw) / 2, iy = (icon.top + icon.bottom - ih) / 2;
                dc->DrawBitmap(bmp.Get(), D2D1::RectF(ix, iy, ix + iw, iy + ih), 1.0f, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
            }
        } else if (it.kind == clip::Item::Files) {
            GFolderLine(dc, Inset(icon, 5, 5), tc);
        } else {
            // A small "Aa" for text.
            StrokeRR(dc, Inset(icon, 3, 3), 6, Alpha(tc, 0.55f), 1.2f);
            Text(dc, L"Aa", icon, 12.0f, tc, kCenter, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        }
        Text(dc, it.Line(), D2D1::RectF(icon.right + 12, row.top, row.right - 70, row.bottom), 14.0f, tc);
        const std::wstring age = it.pinned ? mc::T(L"Pin", L"Pinned") : clip::Age(now - it.at);
        Text(dc, age, D2D1::RectF(row.right - 66, row.top, row.right - 12, row.bottom), 12.0f, sc, ui::kRight);
        y += kRowH;
    }
    if (shown_.empty()) y += kRowH;
    // Footer: how to use it, and Clear.
    const D2D1_RECT_F foot = D2D1::RectF(panel.left + 16, panel.bottom - kFootH - 2, panel.right - 16, panel.bottom - 2);
    Text(dc, mc::T(L"Enter tempel · klik kanan buat pin atau hapus", L"Enter to paste · right-click to pin or delete"), foot, 11.5f, th.text3);
    const std::wstring clr = mc::T(L"Hapus semua", L"Clear All");
    const float cw = Measure(clr, 11.5f).width + 16;
    const D2D1_RECT_F cb = D2D1::RectF(foot.right - cw, foot.top + 4, foot.right, foot.bottom - 4);
    const bool hot = HitArea(kClear, cb);
    if (hot) FillRR(dc, cb, 6, Alpha(th.text, 0.10f));
    Text(dc, clr, cb, 11.5f, th.text2, kCenter);
}
