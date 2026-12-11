#include "tray.h"

#include "apps.h"
#include "taskbar.h"

#include <shellapi.h>

#include <atomic>
#include <cstddef>
#include <cstring>
#include <mutex>
#include <thread>

namespace tray {
namespace {

// What Shell_NotifyIcon sends to the taskbar: a signature, the NIM_ message and the icon data
// with 32-bit handles (the same for 32- and 64-bit apps).
struct Nid32 {
    DWORD cbSize;
    DWORD hWnd;
    UINT uID;
    UINT uFlags;
    UINT uCallbackMessage;
    DWORD hIcon;
    WCHAR szTip[128];
    DWORD dwState;
    DWORD dwStateMask;
    WCHAR szInfo[256];
    UINT uTimeoutOrVersion;
    WCHAR szInfoTitle[64];
    DWORD dwInfoFlags;
    GUID guidItem;
    DWORD hBalloonIcon;
};
struct TrayData {
    DWORD signature;
    DWORD message;
    Nid32 nid;
};
static_assert(sizeof(Nid32) == 956, "Windows packs the icon data in 956 bytes");
static_assert(sizeof(TrayData) == 964, "and adds 8 bytes in front");
constexpr DWORD kSignature = 0x34753423;

struct Entry {
    Item item;
    GUID guid = {};
    bool hasGuid = false;
    bool hidden = false;
};

std::mutex g_m;
std::vector<Entry> g_items;
uint64_t g_gen = 0;
HWND g_notify = nullptr;
std::atomic<HWND> g_wnd{nullptr};
std::thread g_thread;
std::atomic<bool> g_posted{false};
std::atomic<ULONGLONG> g_ownUntil{0};
ULONGLONG g_lastBroadcast = 0;
UINT g_taskbarCreated = 0;
const UINT_PTR kRebroadcastTimer = 1;

std::wstring ExeOf(DWORD pid) {
    std::wstring out;
    if (HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
        wchar_t buf[MAX_PATH];
        DWORD size = MAX_PATH;
        if (QueryFullProcessImageNameW(h, 0, buf, &size)) out.assign(buf, size);
        CloseHandle(h);
    }
    const size_t slash = out.find_last_of(L"\\/");
    if (slash != std::wstring::npos) out = out.substr(slash + 1);
    return mc::ToLower(out);
}

std::wstring GuidText(const GUID& g) {
    wchar_t buf[40];
    swprintf(buf, 40, L"%08lX-%04X-%04X-%02X%02X", static_cast<unsigned long>(g.Data1), g.Data2, g.Data3, g.Data4[0], g.Data4[1]);
    return buf;
}

void Post() {
    if (g_notify && !g_posted.exchange(true)) PostMessageW(g_notify, WM_MC_TRAY, 0, 0);
}

HICON IconFromHandle(DWORD h) { return reinterpret_cast<HICON>(static_cast<LONG_PTR>(static_cast<LONG>(h))); }

// Applies one Shell_NotifyIcon message to the list. Returns true if the list changed.
bool Apply(const Parsed& p) {
    const bool byGuid = (p.flags & NIF_GUID) != 0;
    const HWND hwnd = reinterpret_cast<HWND>(static_cast<LONG_PTR>(static_cast<LONG>(p.hwnd)));
    std::lock_guard<std::mutex> lock(g_m);
    auto it = g_items.begin();
    for (; it != g_items.end(); ++it) {
        if (byGuid ? (it->hasGuid && IsEqualGUID(it->guid, p.guid)) : (!it->hasGuid && it->item.hwnd == hwnd && it->item.id == p.id)) break;
    }
    if (p.message == NIM_DELETE) {
        if (it == g_items.end()) return false;
        g_items.erase(it);
        return true;
    }
    if (p.message == NIM_SETVERSION) {
        if (it == g_items.end()) return false;
        it->item.version = p.version;
        return false;
    }
    if (p.message != NIM_ADD && p.message != NIM_MODIFY) return false;
    if (it == g_items.end()) {
        if (p.message == NIM_MODIFY && !byGuid && !hwnd) return false;
        Entry e;
        e.hasGuid = byGuid;
        e.guid = p.guid;
        e.item.hwnd = hwnd;
        e.item.id = p.id;
        if (hwnd) GetWindowThreadProcessId(hwnd, &e.item.pid);
        e.item.exe = e.item.pid ? ExeOf(e.item.pid) : L"";
        e.item.key = (e.item.exe.empty() ? std::wstring(L"app") : e.item.exe) + L"#" + (byGuid ? GuidText(p.guid) : std::to_wstring(p.id));
        g_items.push_back(std::move(e));
        it = g_items.end() - 1;
    }
    Item& item = it->item;
    if (hwnd) item.hwnd = hwnd; // a GUID icon may move to a new window
    if (p.flags & NIF_MESSAGE) item.callback = p.callback;
    if (p.flags & NIF_TIP) {
        std::wstring tip = p.tip;
        const size_t nl = tip.find_first_of(L"\r\n");
        if (nl != std::wstring::npos) tip.resize(nl);
        item.tip = tip;
    }
    if (p.flags & NIF_STATE) {
        const DWORD mask = p.stateMask ? p.stateMask : NIS_HIDDEN;
        if (mask & NIS_HIDDEN) it->hidden = (p.state & NIS_HIDDEN) != 0;
    }
    if ((p.flags & NIF_ICON) && p.icon) {
        IconPixels px;
        if (apps::PixelsFromIcon(IconFromHandle(p.icon), px)) {
            item.icon = std::move(px);
            item.gen = ++g_gen;
        }
    }
    return true;
}

LRESULT Forward(UINT m, WPARAM w, LPARAM l, LRESULT fallback) {
    HWND ex = taskbar::ExplorerTray();
    if (!ex) return fallback;
    DWORD_PTR r = 0;
    if (!SendMessageTimeoutW(ex, m, w, l, SMTO_ABORTIFHUNG, 3000, &r)) return fallback;
    return static_cast<LRESULT>(r);
}

void Broadcast() {
    g_ownUntil = GetTickCount64() + 5000;
    g_lastBroadcast = GetTickCount64();
    if (g_taskbarCreated) SendNotifyMessageW(HWND_BROADCAST, g_taskbarCreated, 0, 0);
}

bool OnTop(HWND ours) { return FindWindowW(L"Shell_TrayWnd", nullptr) == ours; }

LRESULT CALLBACK TrayProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_COPYDATA: {
        const auto* cds = reinterpret_cast<const COPYDATASTRUCT*>(l);
        if (cds && cds->dwData == 1) {
            Parsed p;
            if (Parse(cds->lpData, cds->cbData, p) && Apply(p)) Post();
            Forward(m, w, l, TRUE);
            return TRUE; // the app's icon is shown (by MacClone, and by Explorer when it takes it)
        }
        // App bars, icon positions and the rest: Explorer answers.
        return Forward(m, w, l, 0);
    }
    case WM_TIMER:
        if (w == kRebroadcastTimer) {
            KillTimer(h, kRebroadcastTimer);
            SetWindowPos(h, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            Broadcast();
        }
        return 0;
    case WM_CLOSE:
        DestroyWindow(h);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        // Anything else apps send the taskbar goes on to Explorer, so nothing changes for them.
        if (m >= WM_USER && m < 0xC000) return Forward(m, w, l, 0);
        return DefWindowProcW(h, m, w, l);
    }
}

void ThreadMain() {
    WNDCLASSEXW wc = {sizeof(wc)};
    wc.lpfnWndProc = TrayProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"Shell_TrayWnd";
    RegisterClassExW(&wc);
    HWND h = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, L"Shell_TrayWnd", taskbar::kOurTrayTitle, WS_POPUP, 0, 0, 0, 0,
                             nullptr, nullptr, wc.hInstance, nullptr);
    if (!h) {
        mc::Log(L"Tray: could not make the stand-in window (error %lu)", GetLastError());
        return;
    }
    // Explorer sends some messages only to windows that opted in; let apps' messages through.
    ChangeWindowMessageFilterEx(h, WM_COPYDATA, MSGFLT_ALLOW, nullptr);
    SetWindowPos(h, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    g_wnd = h;
    mc::Log(L"Tray: stand-in started (%ls)", OnTop(h) ? L"on top" : L"below Explorer's");
    Broadcast();
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    g_wnd = nullptr;
    UnregisterClassW(L"Shell_TrayWnd", wc.hInstance);
}

} // namespace

bool Parse(const void* data, size_t size, Parsed& out) {
    // The icon's data must reach at least to the icon handle.
    if (!data || size < offsetof(TrayData, nid) + offsetof(Nid32, szTip)) return false;
    TrayData d;
    std::memset(&d, 0, sizeof(d));
    std::memcpy(&d, data, std::min(size, sizeof(d)));
    if (d.signature != kSignature) return false;
    out = Parsed{};
    out.message = d.message;
    out.hwnd = d.nid.hWnd;
    out.id = d.nid.uID;
    out.flags = d.nid.uFlags;
    out.callback = d.nid.uCallbackMessage;
    out.icon = d.nid.hIcon;
    const size_t have = size - offsetof(TrayData, nid);
    if (have >= offsetof(Nid32, dwState)) {
        size_t n = 0;
        while (n < 128 && d.nid.szTip[n]) ++n;
        out.tip.assign(d.nid.szTip, n);
    } else {
        out.flags &= ~static_cast<UINT>(NIF_TIP);
    }
    if (have >= offsetof(Nid32, szInfo)) {
        out.state = d.nid.dwState;
        out.stateMask = d.nid.dwStateMask;
    } else {
        out.flags &= ~static_cast<UINT>(NIF_STATE);
    }
    if (have >= offsetof(Nid32, szInfoTitle)) out.version = d.nid.uTimeoutOrVersion;
    if (have >= offsetof(Nid32, hBalloonIcon)) out.guid = d.nid.guidItem;
    else out.flags &= ~static_cast<UINT>(NIF_GUID);
    return true;
}

std::vector<uint8_t> Pack(DWORD message, DWORD hwnd, UINT id, UINT flags, UINT callback, const std::wstring& tip, DWORD state,
                          DWORD stateMask, UINT version) {
    TrayData d;
    std::memset(&d, 0, sizeof(d));
    d.signature = kSignature;
    d.message = message;
    d.nid.cbSize = sizeof(Nid32);
    d.nid.hWnd = hwnd;
    d.nid.uID = id;
    d.nid.uFlags = flags;
    d.nid.uCallbackMessage = callback;
    wcsncpy(d.nid.szTip, tip.c_str(), 127);
    d.nid.dwState = state;
    d.nid.dwStateMask = stateMask;
    d.nid.uTimeoutOrVersion = version;
    std::vector<uint8_t> out(sizeof(d));
    std::memcpy(out.data(), &d, sizeof(d));
    return out;
}

void FeedForTest(const std::vector<uint8_t>& data) {
    Parsed p;
    if (Parse(data.data(), data.size(), p) && Apply(p)) Post();
}

void ClearForTest() {
    std::lock_guard<std::mutex> lock(g_m);
    g_items.clear();
}

void Start(HWND notify) {
    g_notify = notify;
    if (!g_taskbarCreated) g_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    if (g_thread.joinable()) return;
    g_thread = std::thread(ThreadMain);
}

void Stop() {
    if (!g_thread.joinable()) return;
    for (int i = 0; i < 50 && !g_wnd; ++i) Sleep(10);
    if (HWND h = g_wnd) PostMessageW(h, WM_CLOSE, 0, 0);
    g_thread.join();
    std::lock_guard<std::mutex> lock(g_m);
    g_items.clear();
}

bool Running() { return g_wnd != nullptr; }

std::vector<Item> Items() {
    g_posted = false;
    std::vector<Item> out;
    std::lock_guard<std::mutex> lock(g_m);
    for (auto it = g_items.begin(); it != g_items.end();) {
        // An app that quit without removing its icon: drop it, like Explorer does on a mouse-over.
        if (it->item.hwnd && !IsWindow(it->item.hwnd)) {
            it = g_items.erase(it);
            continue;
        }
        if (!it->hidden && !it->item.icon.Empty()) out.push_back(it->item);
        ++it;
    }
    return out;
}

void KeepOnTop() {
    HWND h = g_wnd;
    if (!h || OnTop(h)) return;
    SetWindowPos(h, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
    // Icons added while Explorer's tray was on top went only to Explorer: ask apps again (not often).
    if (GetTickCount64() - g_lastBroadcast > 15000) SetTimer(h, kRebroadcastTimer, 300, nullptr);
}

bool OwnBroadcast() { return GetTickCount64() < g_ownUntil; }

void ExplorerRestarted() {
    if (HWND h = g_wnd) SetTimer(h, kRebroadcastTimer, 2500, nullptr);
}

void Click(const Item& item, Mouse m, POINT at) {
    if (!item.hwnd || !IsWindow(item.hwnd) || !item.callback) return;
    AllowSetForegroundWindow(item.pid ? item.pid : ASFW_ANY);
    const bool v4 = item.version >= NOTIFYICON_VERSION_4;
    auto send = [&](UINT msg) {
        if (v4)
            SendNotifyMessageW(item.hwnd, item.callback, MAKEWPARAM(at.x, at.y), MAKELPARAM(msg, item.id));
        else
            SendNotifyMessageW(item.hwnd, item.callback, item.id, msg);
    };
    send(WM_MOUSEMOVE);
    switch (m) {
    case Mouse::Left:
        send(WM_LBUTTONDOWN);
        send(WM_LBUTTONUP);
        if (v4) send(NIN_SELECT);
        break;
    case Mouse::Double:
        send(WM_LBUTTONDBLCLK);
        send(WM_LBUTTONUP);
        break;
    case Mouse::Right:
        send(WM_RBUTTONDOWN);
        send(WM_RBUTTONUP);
        if (v4) send(WM_CONTEXTMENU);
        break;
    }
}

} // namespace tray
