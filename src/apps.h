// Finding app windows, loading icons and names, launching and switching apps, the list of
// installed apps for the launcher, and folder contents for the dock's folders.
#pragma once
#include "common.h"

struct AppWindow {
    HWND hwnd = nullptr;
    std::wstring key;   // grouping key: lowercase exe path, or "aumid:<id>" for Store apps
    std::wstring exe;   // full exe path ("" for Store apps)
    std::wstring aumid; // AppUserModelID for Store apps hosted by ApplicationFrameHost
};

struct InstalledApp {
    std::wstring name;   // display name
    std::wstring entry;  // what LaunchAsync takes: a path or "aumid:<id>"
    std::wstring icon;   // shell parsing name for the icon
    std::wstring lower;  // name in lower case, for searching
};

struct StackItem {
    std::wstring name;
    std::wstring path;
    bool folder = false;
    FILETIME modified = {};
};

namespace apps {

// True for MacClone's own windows.
bool IsOwnWindow(HWND h);
// True for windows that would show in Alt+Tab.
bool IsAppWindow(HWND h);

// Top-level windows that would show in Alt+Tab, in Z order (most recent first).
std::vector<AppWindow> EnumAppWindows();
// The app a window belongs to (key as in AppWindow), or "" if it is not an app window.
AppWindow DescribeWindow(HWND h);

// Grouping key for a pinned entry (path, .lnk or "aumid:...").
std::wstring KeyForEntry(const std::wstring& entry);
// Friendly name for a pinned entry or exe path.
std::wstring NameForEntry(const std::wstring& entry);
// Friendly name of the app that owns a window (cached).
std::wstring AppNameForWindow(HWND h);
// Shell parsing name used to load the entry's icon.
std::wstring IconSourceForEntry(const std::wstring& entry);

// Loads a shell icon at the given pixel size. Returns false if nothing could be loaded.
bool LoadIcon(const std::wstring& parsingName, int px, IconPixels& out);

// Starts an entry on a background thread so nothing ever stalls.
void LaunchAsync(const std::wstring& entry);
// Opens a file, folder or URL with its default app (background thread).
void OpenAsync(const std::wstring& target, const std::wstring& args = L"");

void ShowInFolder(const std::wstring& path);
void OpenRecycleBin();
void EmptyRecycleBin(HWND owner);
bool RecycleBinHasItems();

// Installed apps (Start menu and Store apps). Slow: call on a worker thread.
std::vector<InstalledApp> IndexInstalledApps();
std::vector<InstalledApp> IndexAppsFolder();

// The user's Downloads folder.
std::wstring DownloadsDir();
// Newest first. Slow for big folders: call on a worker thread.
std::vector<StackItem> ListFolder(const std::wstring& dir, size_t max);

// True if the window covers its whole monitor (games, videos, presentations).
bool IsFullscreen(HWND hwnd);

// Dark mode for apps.
bool SystemUsesDarkTheme();

// The main window of an app to bring forward, restoring it if minimized.
void Activate(HWND h);

} // namespace apps
