#include "apps.h"

#include <dwmapi.h>
#include <objbase.h>
#include <propsys.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <commoncontrols.h>

#include <algorithm>
#include <cwctype>
#include <mutex>
#include <thread>
#include <unordered_map>

using mc::EndsWithI;
using mc::StartsWithI;
using mc::ToLower;

namespace {

// PKEY_AppUserModel_ID, defined here so no extra GUID library is needed.
const PROPERTYKEY kPkeyAumid = {{0x9F4C2855, 0x9F79, 0x4B39, {0xA8, 0xD0, 0xE1, 0xD4, 0x2D, 0xE1, 0xD5, 0xF3}}, 5};
const wchar_t kAumidPrefix[] = L"aumid:";

std::unordered_map<DWORD, std::wstring> g_pidPath;

std::wstring ProcessPath(DWORD pid) {
    auto it = g_pidPath.find(pid);
    if (it != g_pidPath.end()) return it->second;
    std::wstring result;
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (h) {
        wchar_t buf[MAX_PATH * 2] = {};
        DWORD size = static_cast<DWORD>(std::size(buf));
        if (QueryFullProcessImageNameW(h, 0, buf, &size)) result.assign(buf, size);
        CloseHandle(h);
    }
    g_pidPath[pid] = result;
    return result;
}

std::wstring WindowAumid(HWND hwnd) {
    std::wstring id;
    ComPtr<IPropertyStore> store;
    if (SUCCEEDED(SHGetPropertyStoreForWindow(hwnd, IID_PPV_ARGS(&store)))) {
        PROPVARIANT v;
        PropVariantInit(&v);
        if (SUCCEEDED(store->GetValue(kPkeyAumid, &v)) && v.vt == VT_LPWSTR && v.pwszVal) id = v.pwszVal;
        PropVariantClear(&v);
    }
    return id;
}

std::wstring FileStem(const std::wstring& path) {
    size_t slash = path.find_last_of(L"\\/");
    std::wstring name = slash == std::wstring::npos ? path : path.substr(slash + 1);
    if (name.empty()) return path;
    DWORD attrs = GetFileAttributesW(path.c_str());
    if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY)) return name;
    size_t dot = name.find_last_of(L'.');
    if (dot != std::wstring::npos && dot > 0) name.resize(dot);
    return name;
}

std::wstring ParentDir(const std::wstring& path) {
    size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? L"" : path.substr(0, slash);
}

std::wstring FileDescription(const std::wstring& path) {
    DWORD handle = 0;
    DWORD size = GetFileVersionInfoSizeW(path.c_str(), &handle);
    if (!size) return L"";
    std::vector<BYTE> buf(size);
    if (!GetFileVersionInfoW(path.c_str(), 0, size, buf.data())) return L"";
    struct LangCp { WORD lang, cp; };
    LangCp* tr = nullptr;
    UINT len = 0;
    if (!VerQueryValueW(buf.data(), L"\\VarFileInfo\\Translation", reinterpret_cast<void**>(&tr), &len) ||
        len < sizeof(LangCp))
        return L"";
    wchar_t q[128];
    wsprintfW(q, L"\\StringFileInfo\\%04x%04x\\FileDescription", tr[0].lang, tr[0].cp);
    wchar_t* val = nullptr;
    if (VerQueryValueW(buf.data(), q, reinterpret_cast<void**>(&val), &len) && val && len > 1) return val;
    return L"";
}

std::wstring ResolveShortcut(const std::wstring& lnk) {
    std::wstring target;
    ComPtr<IShellLinkW> link;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link)))) return target;
    ComPtr<IPersistFile> file;
    if (FAILED(link.As(&file)) || FAILED(file->Load(lnk.c_str(), STGM_READ))) return target;
    wchar_t buf[MAX_PATH * 2] = {};
    if (SUCCEEDED(link->GetPath(buf, static_cast<int>(std::size(buf)), nullptr, SLGP_RAWPATH)) && buf[0]) {
        wchar_t expanded[MAX_PATH * 2] = {};
        if (ExpandEnvironmentStringsW(buf, expanded, static_cast<DWORD>(std::size(expanded)))) target = expanded;
        else target = buf;
    }
    return target;
}

bool IsAumidEntry(const std::wstring& entry) { return StartsWithI(entry, kAumidPrefix); }
std::wstring AumidOf(const std::wstring& entry) { return entry.substr(std::size(kAumidPrefix) - 1); }

bool HBitmapToPixels(HBITMAP hb, IconPixels& out, bool* hadAlpha = nullptr) {
    BITMAP bm = {};
    if (!GetObjectW(hb, sizeof(bm), &bm)) return false;
    const int w = bm.bmWidth, h = bm.bmHeight < 0 ? -bm.bmHeight : bm.bmHeight;
    if (w <= 0 || h <= 0) return false;
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h; // top-down rows
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    out.w = w;
    out.h = h;
    out.px.assign(static_cast<size_t>(w) * h * 4, 0);
    HDC dc = GetDC(nullptr);
    const int lines = GetDIBits(dc, hb, 0, h, out.px.data(), &bi, DIB_RGB_COLORS);
    ReleaseDC(nullptr, dc);
    if (lines != h) {
        out = IconPixels{};
        return false;
    }
    // Icons usually come back premultiplied; fix the ones that are not, and those without alpha.
    bool anyAlpha = false, straight = false;
    for (size_t i = 0; i < out.px.size(); i += 4) {
        const uint8_t a = out.px[i + 3];
        if (a) anyAlpha = true;
        if (out.px[i] > a || out.px[i + 1] > a || out.px[i + 2] > a) straight = true;
    }
    if (hadAlpha) *hadAlpha = anyAlpha;
    for (size_t i = 0; i < out.px.size(); i += 4) {
        if (!anyAlpha) {
            out.px[i + 3] = 255;
        } else if (straight) {
            const unsigned a = out.px[i + 3];
            out.px[i] = static_cast<uint8_t>(out.px[i] * a / 255);
            out.px[i + 1] = static_cast<uint8_t>(out.px[i + 1] * a / 255);
            out.px[i + 2] = static_cast<uint8_t>(out.px[i + 2] * a / 255);
        }
    }
    return true;
}

// An icon handle to premultiplied pixels. Old icons without an alpha channel get their
// transparency from the icon's mask instead of showing a solid square.
bool HIconToPixels(HICON icon, IconPixels& out) {
    ICONINFO ii = {};
    if (!GetIconInfo(icon, &ii)) return false;
    bool alpha = false, ok = false;
    if (ii.hbmColor) ok = HBitmapToPixels(ii.hbmColor, out, &alpha);
    if (ok && !alpha && ii.hbmMask) {
        IconPixels mask;
        bool dummy;
        if (HBitmapToPixels(ii.hbmMask, mask, &dummy) && mask.w == out.w && mask.h >= out.h) {
            for (size_t i = 0; i < out.px.size(); i += 4) {
                const bool clear = mask.px[i] != 0; // mask bit set = transparent
                if (clear) out.px[i] = out.px[i + 1] = out.px[i + 2] = out.px[i + 3] = 0;
                else out.px[i + 3] = 255;
            }
        }
    }
    if (ii.hbmColor) DeleteObject(ii.hbmColor);
    if (ii.hbmMask) DeleteObject(ii.hbmMask);
    return ok;
}

// The shell's own icon for an item, from the system image list (largest size that fits).
bool SystemListIcon(const std::wstring& parsingName, int px, IconPixels& out) {
    PIDLIST_ABSOLUTE pidl = nullptr;
    if (FAILED(SHParseDisplayName(parsingName.c_str(), nullptr, &pidl, 0, nullptr)) || !pidl) return false;
    SHFILEINFOW sfi = {};
    const bool found = SHGetFileInfoW(reinterpret_cast<LPCWSTR>(pidl), 0, &sfi, sizeof(sfi), SHGFI_PIDL | SHGFI_SYSICONINDEX) != 0;
    CoTaskMemFree(pidl);
    if (!found) return false;
    ComPtr<IImageList> list;
    const int which = px > 48 ? SHIL_JUMBO : SHIL_EXTRALARGE;
    if (FAILED(SHGetImageList(which, IID_PPV_ARGS(&list))) && FAILED(SHGetImageList(SHIL_EXTRALARGE, IID_PPV_ARGS(&list))))
        return false;
    HICON icon = nullptr;
    if (FAILED(list->GetIcon(sfi.iIcon, ILD_TRANSPARENT, &icon)) || !icon) return false;
    const bool ok = HIconToPixels(icon, out);
    DestroyIcon(icon);
    return ok;
}

} // namespace

namespace apps {

std::wstring ShortcutTarget(const std::wstring& lnk) { return ResolveShortcut(lnk); }


bool PixelsFromIcon(HICON icon, IconPixels& out) { return icon && HIconToPixels(icon, out); }
bool PixelsFromBitmap(HBITMAP bmp, IconPixels& out) { return bmp && HBitmapToPixels(bmp, out); }

bool IsOwnWindow(HWND h) {
    wchar_t cls[64] = {};
    GetClassNameW(h, cls, 64);
    return StartsWithI(cls, L"MacClone.");
}

bool IsAppWindow(HWND h) {
    if (!IsWindowVisible(h)) return false;
    const LONG_PTR ex = GetWindowLongPtrW(h, GWL_EXSTYLE);
    const bool appWindow = (ex & WS_EX_APPWINDOW) != 0;
    if ((ex & WS_EX_TOOLWINDOW) && !appWindow) return false;
    if (GetWindow(h, GW_OWNER) && !appWindow) return false;
    if ((ex & WS_EX_NOACTIVATE) && !appWindow) return false;
    BOOL cloaked = FALSE;
    if (SUCCEEDED(DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) return false;
    wchar_t cls[64] = {};
    GetClassNameW(h, cls, 64);
    static const wchar_t* skip[] = {L"Progman", L"WorkerW", L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd"};
    for (auto s : skip)
        if (lstrcmpiW(cls, s) == 0) return false;
    if (StartsWithI(cls, L"MacClone.")) return false;
    if (GetWindowTextLengthW(h) == 0) return false;
    return true;
}

AppWindow DescribeWindow(HWND h) {
    AppWindow w;
    w.hwnd = h;
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    w.exe = ProcessPath(pid);
    if (w.exe.empty()) return w;
    if (EndsWithI(w.exe, L"\\ApplicationFrameHost.exe")) {
        w.aumid = WindowAumid(h);
        if (w.aumid.empty()) {
            w.exe.clear();
            return w;
        }
        w.key = ToLower(std::wstring(kAumidPrefix) + w.aumid);
        w.exe.clear();
    } else {
        w.key = ToLower(w.exe);
    }
    return w;
}

std::wstring AppNameForWindow(HWND h) {
    static std::unordered_map<std::wstring, std::wstring> cache;
    AppWindow w = DescribeWindow(h);
    if (w.key.empty()) return L"";
    auto it = cache.find(w.key);
    if (it != cache.end()) return it->second;
    std::wstring name = NameForEntry(w.aumid.empty() ? w.exe : std::wstring(kAumidPrefix) + w.aumid);
    cache[w.key] = name;
    return name;
}

std::vector<AppWindow> EnumAppWindows() {
    struct Ctx {
        std::vector<HWND> hwnds;
    } ctx;
    EnumWindows(
        [](HWND h, LPARAM lp) -> BOOL {
            if (IsAppWindow(h)) reinterpret_cast<Ctx*>(lp)->hwnds.push_back(h);
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&ctx));

    std::vector<AppWindow> out;
    std::unordered_map<DWORD, std::wstring> seen;
    for (HWND h : ctx.hwnds) {
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        if (pid == GetCurrentProcessId()) continue;
        AppWindow w = DescribeWindow(h);
        seen[pid] = ProcessPath(pid);
        if (w.key.empty()) continue;
        out.push_back(std::move(w));
    }
    // Forget processes that no longer have windows, so a reused process id is looked up again.
    for (auto it = g_pidPath.begin(); it != g_pidPath.end();) {
        if (seen.count(it->first)) ++it;
        else it = g_pidPath.erase(it);
    }
    return out;
}

std::wstring KeyForEntry(const std::wstring& entry) {
    if (IsAumidEntry(entry)) return ToLower(entry);
    if (EndsWithI(entry, L".lnk")) {
        std::wstring target = ResolveShortcut(entry);
        if (!target.empty()) return ToLower(target);
    }
    return ToLower(entry);
}

std::wstring NameForEntry(const std::wstring& entry) {
    if (IsAumidEntry(entry)) {
        std::wstring name;
        ComPtr<IShellItem> item;
        std::wstring parsing = L"shell:AppsFolder\\" + AumidOf(entry);
        if (SUCCEEDED(SHCreateItemFromParsingName(parsing.c_str(), nullptr, IID_PPV_ARGS(&item)))) {
            PWSTR s = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_NORMALDISPLAY, &s)) && s) {
                name = s;
                CoTaskMemFree(s);
            }
        }
        return name.empty() ? AumidOf(entry) : name;
    }
    if (EndsWithI(entry, L"\\explorer.exe")) return L"File Explorer";
    if (EndsWithI(entry, L".exe")) {
        std::wstring d = FileDescription(entry);
        if (!d.empty()) return d;
    }
    return FileStem(entry);
}

std::wstring IconSourceForEntry(const std::wstring& entry) {
    if (IsAumidEntry(entry)) return L"shell:AppsFolder\\" + AumidOf(entry);
    return entry;
}

namespace {
// Whether a picture has something to show: an icon that came back fully transparent counts as
// not loaded, so the next source is tried instead of leaving an empty tile.
bool HasShape(const IconPixels& p) {
    if (p.Empty()) return false;
    size_t visible = 0;
    for (size_t i = 3; i < p.px.size(); i += 4)
        if (p.px[i] > 24) ++visible;
    return visible * 50 >= p.px.size() / 4; // at least 2% of the pixels
}

// Square icons (a solid plate with sharp corners, like many desktop apps' and old icons) get
// the same rounded corners as every other tile in the dock and the launcher.
void RoundSquareCornersImpl(IconPixels& p) {
    if (p.Empty()) return;
    const int w = p.w, h = p.h;
    auto alpha = [&](int x, int y) { return p.px[(static_cast<size_t>(y) * w + x) * 4 + 3]; };
    // Bounding box of the solid part.
    int x0 = w, y0 = h, x1 = -1, y1 = -1;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            if (alpha(x, y) > 200) {
                x0 = std::min(x0, x);
                y0 = std::min(y0, y);
                x1 = std::max(x1, x);
                y1 = std::max(y1, y);
            }
    if (x1 < 0) return;
    const int bw = x1 - x0 + 1, bh = y1 - y0 + 1;
    if (bw < w / 2 || bh < h / 2) return;
    // Square corners: at least three of the box's corners are solid.
    const int in = std::max(1, std::min(bw, bh) / 64);
    int solid = 0;
    for (auto [cx, cy] : {std::pair{x0 + in, y0 + in}, {x1 - in, y0 + in}, {x0 + in, y1 - in}, {x1 - in, y1 - in}})
        if (alpha(cx, cy) > 200) ++solid;
    if (solid < 3) return;
    const float r = 0.2237f * std::min(bw, bh);
    const float L = static_cast<float>(x0), T = static_cast<float>(y0), R = static_cast<float>(x1 + 1), B = static_cast<float>(y1 + 1);
    for (int y = y0; y <= y1; ++y)
        for (int x = x0; x <= x1; ++x) {
            const float px = x + 0.5f, py = y + 0.5f;
            const float cx = px < L + r ? L + r : (px > R - r ? R - r : px);
            const float cy = py < T + r ? T + r : (py > B - r ? B - r : py);
            if (cx == px || cy == py) continue; // not in a corner
            const float d = std::sqrt((px - cx) * (px - cx) + (py - cy) * (py - cy));
            const float cover = std::clamp(r - d + 0.5f, 0.0f, 1.0f);
            if (cover >= 1.0f) continue;
            uint8_t* q = &p.px[(static_cast<size_t>(y) * w + x) * 4];
            for (int k = 0; k < 4; ++k) q[k] = static_cast<uint8_t>(q[k] * cover + 0.5f);
        }
}

bool FactoryIcon(const std::wstring& parsingName, int px, IconPixels& out) {
    ComPtr<IShellItemImageFactory> factory;
    if (FAILED(SHCreateItemFromParsingName(parsingName.c_str(), nullptr, IID_PPV_ARGS(&factory)))) return false;
    HBITMAP hb = nullptr;
    SIZE size = {px, px};
    if (FAILED(factory->GetImage(size, SIIGBF_ICONONLY, &hb)) || !hb) return false;
    bool alpha = true;
    const bool ok = HBitmapToPixels(hb, out, &alpha);
    DeleteObject(hb);
    if (ok && !alpha) {
        // No transparency in the picture: the icon's mask knows the shape.
        IconPixels better;
        if (SystemListIcon(parsingName, px, better) && HasShape(better)) out = std::move(better);
    }
    return ok && HasShape(out);
}

// The icon resource inside a program file, at the size asked for (Windows scales the nearest).
bool FileIcon(const std::wstring& path, int px, IconPixels& out) {
    HICON icon = nullptr;
    UINT id = 0;
    if (PrivateExtractIconsW(path.c_str(), 0, px, px, &icon, &id, 1, LR_DEFAULTCOLOR) != 1 || !icon) return false;
    const bool ok = HIconToPixels(icon, out);
    DestroyIcon(icon);
    return ok && HasShape(out);
}
} // namespace

void RoundSquareCorners(IconPixels& p) { RoundSquareCornersImpl(p); }

bool LoadIcon(const std::wstring& parsingName, int px, IconPixels& out) {
    out = IconPixels{};
    bool ok = FactoryIcon(parsingName, px, out);
    if (!ok) ok = SystemListIcon(parsingName, px, out) && HasShape(out);
    if (!ok && EndsWithI(parsingName, L"\\explorer.exe"))
        ok = FactoryIcon(L"shell:AppsFolder\\Microsoft.Windows.Explorer", px, out);
    if (!ok && (EndsWithI(parsingName, L".exe") || EndsWithI(parsingName, L".dll") || EndsWithI(parsingName, L".ico")))
        ok = FileIcon(parsingName, px, out);
    if (!ok && EndsWithI(parsingName, L".lnk")) {
        const std::wstring target = ResolveShortcut(parsingName);
        if (!target.empty() && !EndsWithI(target, L".lnk")) return LoadIcon(target, px, out);
    }
    if (!ok) {
        out = IconPixels{};
        return false;
    }
    RoundSquareCornersImpl(out);
    return true;
}

void LaunchAsync(const std::wstring& entry) {
    AllowSetForegroundWindow(ASFW_ANY);
    std::thread([entry] {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        std::wstring file = IsAumidEntry(entry) ? L"shell:AppsFolder\\" + AumidOf(entry) : entry;
        std::wstring dir = (!IsAumidEntry(entry) && EndsWithI(entry, L".exe")) ? ParentDir(entry) : L"";
        SHELLEXECUTEINFOW sei = {};
        sei.cbSize = sizeof(sei);
        sei.fMask = SEE_MASK_NOASYNC;
        sei.lpVerb = L"open";
        sei.lpFile = file.c_str();
        sei.lpDirectory = dir.empty() ? nullptr : dir.c_str();
        sei.nShow = SW_SHOWNORMAL;
        ShellExecuteExW(&sei);
        CoUninitialize();
    }).detach();
}

void OpenAsync(const std::wstring& target, const std::wstring& args) {
    AllowSetForegroundWindow(ASFW_ANY);
    std::thread([target, args] {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        SHELLEXECUTEINFOW sei = {};
        sei.cbSize = sizeof(sei);
        sei.fMask = SEE_MASK_NOASYNC;
        sei.lpVerb = nullptr;
        sei.lpFile = target.c_str();
        sei.lpParameters = args.empty() ? nullptr : args.c_str();
        sei.nShow = SW_SHOWNORMAL;
        ShellExecuteExW(&sei);
        CoUninitialize();
    }).detach();
}

void ShowInFolder(const std::wstring& path) {
    std::wstring args = L"/select,\"" + path + L"\"";
    ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
}

const wchar_t* RecycleBinParsingName() { return L"::{645FF040-5081-101B-9F08-08002B30309D}"; }

void OpenRecycleBin() {
    AllowSetForegroundWindow(ASFW_ANY);
    ShellExecuteW(nullptr, L"open", L"explorer.exe", L"shell:RecycleBinFolder", nullptr, SW_SHOWNORMAL);
}

void EmptyRecycleBin(HWND owner) { SHEmptyRecycleBinW(owner, nullptr, 0); }

bool RecycleBinHasItems() {
    SHQUERYRBINFO info = {};
    info.cbSize = sizeof(info);
    if (FAILED(SHQueryRecycleBinW(nullptr, &info))) return false;
    return info.i64NumItems > 0;
}

bool IsFullscreen(HWND hwnd) {
    if (!hwnd || IsOwnWindow(hwnd) || hwnd == GetDesktopWindow() || hwnd == GetShellWindow()) return false;
    wchar_t cls[64] = {};
    GetClassNameW(hwnd, cls, 64);
    if (!lstrcmpiW(cls, L"Progman") || !lstrcmpiW(cls, L"WorkerW") || !lstrcmpiW(cls, L"Shell_TrayWnd")) return false;
    HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONULL);
    if (!mon) return false;
    MONITORINFO mi = {};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(mon, &mi)) return false;
    RECT r = {};
    if (!GetWindowRect(hwnd, &r)) return false;
    if (GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_CAPTION) {
        // A maximized window with a title bar is not full screen.
        if ((GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_CAPTION) == WS_CAPTION) return false;
    }
    return r.left <= mi.rcMonitor.left && r.top <= mi.rcMonitor.top && r.right >= mi.rcMonitor.right &&
           r.bottom >= mi.rcMonitor.bottom;
}

bool SystemUsesDarkTheme() {
    DWORD light = 1, size = sizeof(light);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"SystemUsesLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &size);
    return light == 0;
}

void Activate(HWND h) {
    if (!h) return;
    if (IsIconic(h)) ShowWindowAsync(h, SW_RESTORE);
    // Windows only lets the app in front move focus; a tiny Alt tap makes Windows accept it.
    if (!SetForegroundWindow(h)) {
        INPUT in[2] = {};
        in[0].type = in[1].type = INPUT_KEYBOARD;
        in[0].ki.wVk = in[1].ki.wVk = VK_MENU;
        in[1].ki.dwFlags = KEYEVENTF_KEYUP;
        SendInput(2, in, sizeof(INPUT));
        SetForegroundWindow(h);
    }
}

std::wstring DownloadsDir() {
    PWSTR p = nullptr;
    std::wstring out;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Downloads, 0, nullptr, &p)) && p) out = p;
    if (p) CoTaskMemFree(p);
    return out;
}

std::vector<StackItem> ListFolder(const std::wstring& dir, size_t max) {
    std::vector<StackItem> out;
    if (dir.empty()) return out;
    WIN32_FIND_DATAW fd;
    HANDLE f = FindFirstFileExW((dir + L"\\*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr,
                                FIND_FIRST_EX_LARGE_FETCH);
    if (f == INVALID_HANDLE_VALUE) return out;
    do {
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        if (fd.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) continue;
        if (EndsWithI(fd.cFileName, L".crdownload") || EndsWithI(fd.cFileName, L".part") ||
            EndsWithI(fd.cFileName, L".tmp"))
            continue;
        StackItem it;
        it.name = fd.cFileName;
        it.path = dir + L"\\" + fd.cFileName;
        it.folder = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        it.modified = fd.ftLastWriteTime;
        out.push_back(std::move(it));
    } while (FindNextFileW(f, &fd));
    FindClose(f);
    std::sort(out.begin(), out.end(),
              [](const StackItem& a, const StackItem& b) { return CompareFileTime(&a.modified, &b.modified) > 0; });
    if (out.size() > max) out.resize(max);
    return out;
}

namespace {
// Fallback when shell:AppsFolder can't be listed: walk the Start menu's Programs folders.
void ScanStartMenu(const std::wstring& dir, int depth, std::vector<InstalledApp>& out,
                   std::unordered_map<std::wstring, bool>& seen) {
    if (depth > 4) return;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileExW((dir + L"\\*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, 0);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        const std::wstring n = fd.cFileName;
        if (n == L"." || n == L"..") continue;
        const std::wstring full = dir + L"\\" + n;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (ToLower(n) != L"startup") ScanStartMenu(full, depth + 1, out, seen);
            continue;
        }
        if (!EndsWithI(n, L".lnk") && !EndsWithI(n, L".exe") && !EndsWithI(n, L".appref-ms")) continue;
        InstalledApp a;
        a.name = n.substr(0, n.rfind(L'.'));
        a.lower = ToLower(a.name);
        if (a.lower.find(L"uninstall") != std::wstring::npos || a.lower.find(L"hapus instalan") != std::wstring::npos)
            continue;
        a.entry = full;
        a.icon = full;
        const std::wstring target = EndsWithI(n, L".lnk") ? ResolveShortcut(full) : full;
        if (!IsRealApp(a.name, target)) continue;
        if (seen.count(a.lower)) continue;
        seen[a.lower] = true;
        out.push_back(std::move(a));
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

} // namespace

std::vector<InstalledApp> IndexStartMenuFolder(const std::wstring& dir) {
    std::vector<InstalledApp> out;
    std::unordered_map<std::wstring, bool> seen;
    ScanStartMenu(dir, 0, out, seen);
    return out;
}

namespace {
std::vector<InstalledApp> IndexStartMenu() {
    std::vector<InstalledApp> out;
    std::unordered_map<std::wstring, bool> seen;
    for (const KNOWNFOLDERID& id : {FOLDERID_Programs, FOLDERID_CommonPrograms}) {
        PWSTR path = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &path)) && path) ScanStartMenu(path, 0, out, seen);
        CoTaskMemFree(path);
    }
    return out;
}
} // namespace

std::vector<InstalledApp> IndexInstalledApps() {
    std::vector<InstalledApp> out = IndexAppsFolder();
    if (out.empty()) out = IndexStartMenu();
    std::sort(out.begin(), out.end(), [](const InstalledApp& a, const InstalledApp& b) {
        return CompareStringEx(LOCALE_NAME_USER_DEFAULT, LINGUISTIC_IGNORECASE, a.name.c_str(), -1, b.name.c_str(), -1,
                               nullptr, nullptr, 0) == CSTR_LESS_THAN;
    });
    return out;
}

namespace {
const PROPERTYKEY kPkeyLinkTarget = {{0xb9b4b3fc, 0x2b51, 0x4a42, {0xb5, 0xd8, 0x32, 0x41, 0x46, 0xaf, 0xcf, 0x25}}, 2};

std::wstring ItemString(IShellItem* item, const PROPERTYKEY& key) {
    ComPtr<IShellItem2> i2;
    if (FAILED(item->QueryInterface(IID_PPV_ARGS(&i2)))) return L"";
    PWSTR v = nullptr;
    std::wstring out;
    if (SUCCEEDED(i2->GetString(key, &v)) && v) {
        out = v;
        CoTaskMemFree(v);
    }
    return out;
}

bool ContainsAny(const std::wstring& s, std::initializer_list<const wchar_t*> words) {
    for (const wchar_t* w : words)
        if (s.find(w) != std::wstring::npos) return true;
    return false;
}

std::wstring Expand(const std::wstring& s) {
    wchar_t buf[MAX_PATH * 2] = {};
    if (ExpandEnvironmentStringsW(s.c_str(), buf, static_cast<DWORD>(std::size(buf)))) return buf;
    return s;
}
} // namespace

// Whether Start's list entry is something people open as an app (true), or a tool, help file,
// uninstaller, web link or folder that Windows 11's Start keeps out of "All apps" (false).
bool IsRealApp(const std::wstring& name, const std::wstring& target) {
    const std::wstring n = ToLower(name);
    if (n.empty()) return false;
    // Uninstallers, help, documents and links.
    if (ContainsAny(n, {L"uninstall", L"hapus instalan", L"readme", L"read me", L"documentation", L"release notes",
                        L"user guide", L"user manual", L"license", L"website", L"web site", L"online help", L"help and support",
                        L"what's new", L"changelog"}))
        return false;
    if (n == L"help" || EndsWithI(n, L" help")) return false;
    // Developer kit tools (Windows SDK, Visual Studio command prompts) that Start lists in folders.
    if (ContainsAny(n, {L"application verifier", L"debuggable package manager", L"developer command prompt",
                        L"developer powershell", L"native tools command prompt", L"cross tools command prompt",
                        L"windows app cert kit", L"windows kits"}))
        return false;
    // A bare number is a game's folder or id, not an app.
    if (std::all_of(n.begin(), n.end(), [](wchar_t c) { return c >= L'0' && c <= L'9'; })) return false;
    if (target.empty()) return true; // Store apps and apps that registered an id
    const std::wstring t = ToLower(Expand(target));
    for (const wchar_t* ext : {L".url", L".chm", L".txt", L".htm", L".html", L".pdf", L".rtf", L".md", L".msc", L".hlp", L".ini", L".log"})
        if (EndsWithI(t, ext)) return false;
    if (StartsWithI(t, L"http:") || StartsWithI(t, L"https:")) return false;
    const DWORD attr = GetFileAttributesW(t.c_str());
    if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)) return false;
    // Windows Tools (Disk Cleanup, Event Viewer, Defragment...): Windows 11's Start groups these
    // into one "Windows Tools" entry instead of listing them as apps.
    wchar_t sys[MAX_PATH] = {}, wow[MAX_PATH] = {}, win[MAX_PATH] = {};
    GetSystemDirectoryW(sys, MAX_PATH);
    GetSystemWow64DirectoryW(wow, MAX_PATH);
    GetWindowsDirectoryW(win, MAX_PATH);
    const std::wstring sysDir = ToLower(sys) + L"\\", wowDir = ToLower(wow) + L"\\", winDir = ToLower(win) + L"\\";
    const bool inWinRoot = win[0] && StartsWithI(t, winDir) && t.find(L'\\', winDir.size()) == std::wstring::npos;
    const bool inSystem = (sys[0] && StartsWithI(t, sysDir)) || (wow[0] && StartsWithI(t, wowDir)) || inWinRoot;
    if (inSystem) {
        const std::wstring file = t.substr(t.rfind(L'\\') + 1);
        static const wchar_t* keep[] = {L"control.exe", L"taskmgr.exe", L"notepad.exe", L"mspaint.exe", L"snippingtool.exe",
                                        L"magnify.exe", L"osk.exe", L"narrator.exe", L"calc.exe", L"write.exe", L"charmap.exe",
                                        L"explorer.exe"};
        for (const wchar_t* k : keep)
            if (file == k) return true;
        return false;
    }
    return true;
}

namespace {
bool IsSep(wchar_t c) { return !(iswalnum(c)); }

std::vector<std::wstring> Words(const std::wstring& s) {
    std::vector<std::wstring> out;
    std::wstring cur;
    for (wchar_t c : s) {
        if (IsSep(c)) {
            if (!cur.empty()) out.push_back(cur), cur.clear();
        } else cur += c;
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

// Optimal string alignment distance, capped: returns cap+1 once it is over.
int EditDistance(const std::wstring& a, const std::wstring& b, int cap) {
    const size_t n = a.size(), m = b.size();
    if (static_cast<int>(n > m ? n - m : m - n) > cap) return cap + 1;
    std::vector<std::vector<int>> d(n + 1, std::vector<int>(m + 1));
    for (size_t i = 0; i <= n; ++i) d[i][0] = static_cast<int>(i);
    for (size_t j = 0; j <= m; ++j) d[0][j] = static_cast<int>(j);
    for (size_t i = 1; i <= n; ++i)
        for (size_t j = 1; j <= m; ++j) {
            const int cost = a[i - 1] == b[j - 1] ? 0 : 1;
            d[i][j] = std::min({d[i - 1][j] + 1, d[i][j - 1] + 1, d[i - 1][j - 1] + cost});
            if (i > 1 && j > 1 && a[i - 1] == b[j - 2] && a[i - 2] == b[j - 1]) d[i][j] = std::min(d[i][j], d[i - 2][j - 2] + 1);
        }
    return d[n][m];
}

int WordScore(const std::wstring& name, const std::vector<std::wstring>& words, const std::wstring& q) {
    const int len = static_cast<int>(name.size());
    if (name.compare(0, q.size(), q) == 0) return 1000 - len;
    for (size_t i = 0; i < words.size(); ++i)
        if (words[i].compare(0, q.size(), q) == 0) return 800 - static_cast<int>(i) * 4 - len;
    const size_t pos = name.find(q);
    if (pos != std::wstring::npos) return 600 - static_cast<int>(pos) - len;
    return 0;
}
} // namespace

int MatchScore(const std::wstring& rawName, const std::wstring& rawQuery) {
    const std::wstring name = ToLower(rawName);
    std::wstring q = ToLower(rawQuery);
    while (!q.empty() && q.back() == L' ') q.pop_back();
    while (!q.empty() && q.front() == L' ') q.erase(0, 1);
    if (q.empty() || name.empty()) return 0;
    const std::vector<std::wstring> words = Words(name);
    if (int s = WordScore(name, words, q)) return s;
    // Every word of the search somewhere in the name ("chrome google", "code visual").
    const std::vector<std::wstring> qw = Words(q);
    if (qw.size() > 1) {
        int total = 0;
        bool all = true;
        for (const auto& w : qw) {
            const int s = WordScore(name, words, w);
            if (!s) {
                all = false;
                break;
            }
            total += s;
        }
        if (all) return 500 + total / static_cast<int>(qw.size() * 4);
    }
    // Letters in order ("vsc" -> "visual studio code"), starting at a word start.
    {
        std::wstring flat;
        std::vector<bool> start;
        for (size_t i = 0; i < name.size(); ++i) {
            if (IsSep(name[i])) continue;
            start.push_back(i == 0 || IsSep(name[i - 1]));
            flat += name[i];
        }
        std::wstring fq;
        for (wchar_t c : q)
            if (!IsSep(c)) fq += c;
        size_t j = 0;
        int bonus = 0;
        bool firstAtStart = false;
        for (size_t i = 0; i < flat.size() && j < fq.size(); ++i)
            if (flat[i] == fq[j]) {
                if (start[i]) bonus += 20;
                if (j == 0) firstAtStart = start[i];
                ++j;
            }
        if (!fq.empty() && j == fq.size() && firstAtStart && (fq.size() <= 4 || bonus >= 40))
            return 300 + bonus - static_cast<int>(name.size());
    }
    // One typo in a word ("chorme", "notpad"): compare with the start of each word.
    if (q.size() >= 4 && qw.size() == 1) {
        const int cap = q.size() >= 8 ? 2 : 1;
        for (size_t i = 0; i < words.size(); ++i) {
            const std::wstring& w = words[i];
            const std::wstring head = w.substr(0, std::min(w.size(), q.size()));
            const std::wstring head1 = w.substr(0, std::min(w.size(), q.size() + 1));
            const int d = std::min(EditDistance(head, q, cap), EditDistance(head1, q, cap));
            if (d <= cap && head.size() + 1 >= q.size()) return 200 - d * 40 - static_cast<int>(i) * 4 - static_cast<int>(name.size());
        }
    }
    return 0;
}

std::vector<InstalledApp> IndexAppsFolder() {
    // shell:AppsFolder lists everything Start knows: desktop apps from the per-user and all-users
    // Start menu folders, and Store apps. Each entry is opened as shell:AppsFolder\<its id>, the
    // same way Start opens it.
    static const GUID kAppsFolder = {0x1e87508d, 0x89c2, 0x42f0, {0x8a, 0x7e, 0x64, 0x5a, 0x0f, 0x50, 0xca, 0x58}};
    static const GUID kBhidEnumItems = {0x94f60519, 0x2850, 0x4924, {0xaa, 0x5a, 0xd1, 0x5e, 0x84, 0x86, 0x80, 0x39}};
    std::vector<InstalledApp> out;
    ComPtr<IShellItem> folder;
    if (FAILED(SHGetKnownFolderItem(kAppsFolder, KF_FLAG_DEFAULT, nullptr, IID_PPV_ARGS(&folder)))) return out;
    ComPtr<IEnumShellItems> items;
    if (FAILED(folder->BindToHandler(nullptr, kBhidEnumItems, IID_PPV_ARGS(&items)))) return out;
    std::unordered_map<std::wstring, bool> seen;
    for (;;) {
        ComPtr<IShellItem> item;
        ULONG got = 0;
        if (items->Next(1, &item, &got) != S_OK || !got) break;
        PWSTR name = nullptr, parsing = nullptr;
        if (FAILED(item->GetDisplayName(SIGDN_NORMALDISPLAY, &name)) || !name) continue;
        if (FAILED(item->GetDisplayName(SIGDN_PARENTRELATIVEPARSING, &parsing)) || !parsing) {
            CoTaskMemFree(name);
            continue;
        }
        InstalledApp a;
        a.name = name;
        const std::wstring p = parsing;
        CoTaskMemFree(name);
        CoTaskMemFree(parsing);
        if (p.empty()) continue;
        std::wstring target = ItemString(item.Get(), kPkeyLinkTarget);
        // A desktop app without its own id is listed by its path, often under a known folder
        // ({GUID}\Vendor\app.exe); the file system path lets the dock match it to its windows.
        std::wstring path;
        if (p.size() > 2 && (p[1] == L':' || p[0] == L'\\')) path = p;
        else if (p[0] == L'{') {
            PWSTR fs = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &fs)) && fs) {
                path = fs;
                CoTaskMemFree(fs);
            }
        }
        if (target.empty() && !path.empty()) target = path;
        if (!IsRealApp(a.name, target)) continue;
        a.entry = !path.empty() ? path : std::wstring(kAumidPrefix) + p;
        a.icon = L"shell:AppsFolder\\" + p;
        a.lower = ToLower(a.name);
        const std::wstring key = ToLower(a.entry);
        if (seen.count(key)) continue;
        seen[key] = true;
        out.push_back(std::move(a));
    }
    return out;
}

// The window that holds the desktop's icons (Progman, or the WorkerW that took them over).
static HWND DesktopLayer() {
    HWND found = nullptr;
    EnumWindows(
        [](HWND h, LPARAM l) -> BOOL {
            if (FindWindowExW(h, nullptr, L"SHELLDLL_DefView", nullptr)) {
                *reinterpret_cast<HWND*>(l) = h;
                return FALSE;
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&found));
    return found ? found : FindWindowW(L"Progman", nullptr);
}

void SinkToDesktop(HWND h) {
    if (!h) return;
    const UINT f = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE;
    SetWindowPos(h, HWND_NOTOPMOST, 0, 0, 0, 0, f);
    HWND desk = DesktopLayer();
    if (!desk) {
        SetWindowPos(h, HWND_BOTTOM, 0, 0, 0, 0, f);
        return;
    }
    HWND above = GetWindow(desk, GW_HWNDPREV);
    if (above == h) return;
    SetWindowPos(h, above ? above : HWND_TOP, 0, 0, 0, 0, f);
}

} // namespace apps
