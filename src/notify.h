// Notifications from every app (Discord, mail, browsers…), shown as MacClone banners.
//
// Windows keeps each user's notifications in a small database in their own profile
// (%LOCALAPPDATA%\Microsoft\Windows\Notifications\wpndatabase.db). MacClone opens it read-only
// with Windows' own SQLite (winsqlite3.dll), wakes when the folder changes, and reads only the
// rows that arrived since it started. No admin rights, no signed package, nothing injected into
// other apps, nothing written to that database, and nothing stored by MacClone.
//
// Windows' own banners keep showing unless the user turns on "Hide Windows' banners": then
// MacClone sets each app's "show banners" switch off (the notifications still arrive and stay in
// Windows' notification center) and remembers the old value. Quitting, a crash, turning the
// option off or uninstalling puts every switch back.
#pragma once
#include "common.h"

#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace notify {

struct Toast {
    std::wstring aumid; // the app's id, e.g. com.squirrel.Discord.Discord
    std::wstring title, body;
    std::wstring app;  // the app's name, e.g. Discord
    IconPixels icon;   // its icon, 64 px (may be empty)
};

class Feed {
public:
    static Feed& Get();
    // Posts WM_MC_TOASTS to hwnd when new notifications arrive.
    void Start(HWND hwnd);
    void Stop();
    std::vector<Toast> Take();
    // "Reading…", "Working", or why it can't.
    std::wstring Status() const;
    bool Working() const { return working_; }
    // App ids that have notified on this PC (for the banner switches).
    std::vector<std::wstring> KnownApps();
    // For --selftest: queue a toast as if Windows had stored it.
    void InjectForTest(const Toast& t);

private:
    void Thread();
    std::thread thread_;
    HANDLE stop_ = nullptr;
    HWND hwnd_ = nullptr;
    mutable std::mutex mu_;
    std::vector<Toast> pending_;
    std::vector<std::wstring> known_;
    std::wstring status_ = L"Off";
    std::atomic<bool> working_{false};
    std::atomic<bool> posted_{false};
};

// The texts of a toast's XML payload, in order (the first is the title). Attribution lines are left out.
std::vector<std::wstring> ToastTexts(const std::string& xml);

// Windows' own banners, per app.
void HideWindowsBanners(const std::vector<std::wstring>& aumids);
void RestoreWindowsBanners();
bool WindowsBannersHidden();

} // namespace notify
