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
// An icon handle's pixels (premultiplied BGRA); the handle stays the caller's.
bool PixelsFromIcon(HICON icon, IconPixels& out);
// A bitmap's pixels (premultiplied BGRA); the bitmap stays the caller's.
// Puts a window just above the desktop's icons, under every app window.
void SinkToDesktop(HWND h);
bool PixelsFromBitmap(HBITMAP bmp, IconPixels& out);

// Starts an entry on a background thread so nothing ever stalls.
void LaunchAsync(const std::wstring& entry);
// Opens a file, folder or URL with its default app (background thread).
void OpenAsync(const std::wstring& target, const std::wstring& args = L"");

void ShowInFolder(const std::wstring& path);
void OpenRecycleBin();
void EmptyRecycleBin(HWND owner);
bool RecycleBinHasItems();
const wchar_t* RecycleBinParsingName();

// Installed apps (Start menu and Store apps). Slow: call on a worker thread.
std::vector<InstalledApp> IndexInstalledApps();
std::vector<InstalledApp> IndexAppsFolder();
// Whether a Start entry (display name, shortcut target or "") is an app people open, rather
// than an uninstaller, help file, web link, folder, SDK tool or Windows Tools item.
bool IsRealApp(const std::wstring& name, const std::wstring& target);
// How well a search matches an app name, both lower case; higher is better, 0 is no match.
// Accepts prefixes, word starts, substrings, every word of a multi-word search, letters in
// order ("vsc") and one typo in a word of four letters or more ("chorme").
// Lists the apps in one Start menu folder the way the fallback index does (used by the self-test).
std::vector<InstalledApp> IndexStartMenuFolder(const std::wstring& dir);
// Gives a square icon (solid plate with sharp corners) the rounded corners of every other tile.
void RoundSquareCorners(IconPixels& p);
int MatchScore(const std::wstring& name, const std::wstring& query);

// The user's Downloads folder.
std::wstring DownloadsDir();
// Where a .lnk shortcut points ("" when it can't be read).
std::wstring ShortcutTarget(const std::wstring& lnk);
// Newest first. Slow for big folders: call on a worker thread.
std::vector<StackItem> ListFolder(const std::wstring& dir, size_t max);

// True if the window covers its whole monitor (games, videos, presentations).
bool IsFullscreen(HWND hwnd);

// Dark mode for apps.
bool SystemUsesDarkTheme();

// The main window of an app to bring forward, restoring it if minimized.
void Activate(HWND h);

} // namespace apps
