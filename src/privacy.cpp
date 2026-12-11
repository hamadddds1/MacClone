#include "privacy.h"
#include "crash.h"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <thread>

namespace privacy {
namespace {
const wchar_t* kStore = L"Software\\Microsoft\\Windows\\CurrentVersion\\CapabilityAccessManager\\ConsentStore";

std::mutex g_m;
std::vector<User> g_users, g_test;
bool g_testOn = false;
HWND g_notify = nullptr;
std::thread g_thread;
HANDLE g_stop = nullptr;

uint64_t ReadQword(HKEY k, const wchar_t* name) {
    uint64_t v = 0;
    DWORD size = sizeof(v), type = 0;
    if (RegQueryValueExW(k, name, nullptr, &type, reinterpret_cast<BYTE*>(&v), &size) != ERROR_SUCCESS || type != REG_QWORD) return 0;
    return v;
}

// Every app under one capability ("webcam" or "microphone") that is using it now.
void Scan(const wchar_t* capability, bool camera, std::vector<User>& out) {
    auto add = [&](const std::wstring& key) {
        const std::wstring name = FriendlyName(key);
        if (name.empty()) return;
        auto it = std::find_if(out.begin(), out.end(), [&](const User& u) { return _wcsicmp(u.app.c_str(), name.c_str()) == 0; });
        if (it == out.end()) {
            out.push_back(User{name});
            it = out.end() - 1;
        }
        (camera ? it->camera : it->mic) = true;
    };
    auto walk = [&](HKEY parent, bool nonPackaged) {
        wchar_t name[512];
        for (DWORD i = 0;; ++i) {
            DWORD len = 512;
            if (RegEnumKeyExW(parent, i, name, &len, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
            if (!nonPackaged && _wcsicmp(name, L"NonPackaged") == 0) continue;
            HKEY k;
            if (RegOpenKeyExW(parent, name, 0, KEY_READ, &k) != ERROR_SUCCESS) continue;
            if (InUse(ReadQword(k, L"LastUsedTimeStart"), ReadQword(k, L"LastUsedTimeStop"))) add(name);
            RegCloseKey(k);
        }
    };
    const std::wstring path = std::wstring(kStore) + L"\\" + capability;
    HKEY cap;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, path.c_str(), 0, KEY_READ, &cap) != ERROR_SUCCESS) return;
    walk(cap, false);
    HKEY np;
    if (RegOpenKeyExW(cap, L"NonPackaged", 0, KEY_READ, &np) == ERROR_SUCCESS) {
        walk(np, true);
        RegCloseKey(np);
    }
    RegCloseKey(cap);
}

std::vector<User> ScanAll() {
    std::vector<User> u;
    Scan(L"webcam", true, u);
    Scan(L"microphone", false, u);
    std::sort(u.begin(), u.end(), [](const User& a, const User& b) { return _wcsicmp(a.app.c_str(), b.app.c_str()) < 0; });
    return u;
}

bool Same(const std::vector<User>& a, const std::vector<User>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (a[i].app != b[i].app || a[i].camera != b[i].camera || a[i].mic != b[i].mic) return false;
    return true;
}

void Run(HANDLE stop) {
    HKEY store;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kStore, 0, KEY_NOTIFY | KEY_READ, &store) != ERROR_SUCCESS) {
        mc::Log(L"privacy: Windows keeps no camera or microphone list here");
        return;
    }
    HANDLE changed = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    for (;;) {
        // Arm first, then read, so a change between the two is not missed.
        if (RegNotifyChangeKeyValue(store, TRUE, REG_NOTIFY_CHANGE_NAME | REG_NOTIFY_CHANGE_LAST_SET, changed, TRUE) != ERROR_SUCCESS) break;
        std::vector<User> now = ScanAll();
        bool post = false;
        {
            std::lock_guard<std::mutex> lock(g_m);
            if (!Same(now, g_users)) {
                g_users = std::move(now);
                post = true;
            }
        }
        if (post && g_notify) PostMessageW(g_notify, WM_MC_PRIVACY, 0, 0);
        HANDLE h[2] = {stop, changed};
        if (WaitForMultipleObjects(2, h, FALSE, INFINITE) != WAIT_OBJECT_0 + 1) break;
        // Windows writes start and stop in a few steps; let them land.
        if (WaitForSingleObject(stop, 150) == WAIT_OBJECT_0) break;
    }
    CloseHandle(changed);
    RegCloseKey(store);
}
} // namespace

bool InUse(uint64_t started, uint64_t stopped) { return started != 0 && stopped == 0; }

std::wstring FriendlyName(const std::wstring& key) {
    std::wstring n = key;
    const size_t hash = n.rfind(L'#');
    if (hash != std::wstring::npos) {
        // A program outside the Store: its path with # for each backslash.
        n = n.substr(hash + 1);
        if (n.size() > 4 && _wcsicmp(n.c_str() + n.size() - 4, L".exe") == 0) n.resize(n.size() - 4);
        if (!n.empty()) n[0] = towupper(n[0]);
        return n;
    }
    // A Store app: "Publisher.AppName_hash".
    const size_t us = n.find(L'_');
    if (us != std::wstring::npos) n.resize(us);
    const size_t dot = n.rfind(L'.');
    if (dot != std::wstring::npos) n = n.substr(dot + 1);
    if (n == L"WindowsCamera") return L"Camera";
    if (n == L"WindowsSoundRecorder") return L"Sound Recorder";
    if (n.rfind(L"Windows", 0) == 0 && n.size() > 7) n = n.substr(7);
    return n;
}

void Start(HWND notify) {
    if (g_thread.joinable()) return;
    g_notify = notify;
    g_stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HANDLE stop = g_stop;
    g_thread = std::thread([stop] { crash::Guard("privacy", L"Camera and microphone dot", [stop] { Run(stop); }); });
}

void Stop() {
    if (!g_thread.joinable()) return;
    SetEvent(g_stop);
    g_thread.join();
    CloseHandle(g_stop);
    g_stop = nullptr;
}

std::vector<User> Users() {
    std::lock_guard<std::mutex> lock(g_m);
    return g_testOn ? g_test : g_users;
}

bool CameraOn() {
    for (const User& u : Users())
        if (u.camera) return true;
    return false;
}

bool MicOn() {
    for (const User& u : Users())
        if (u.mic) return true;
    return false;
}

void SetTestUsers(const std::vector<User>* users) {
    std::lock_guard<std::mutex> lock(g_m);
    g_testOn = users != nullptr;
    g_test = users ? *users : std::vector<User>();
}

} // namespace privacy
