#include "config.h"

#include <shlobj.h>

namespace {

bool FileExists(const std::wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }

std::wstring ReadStr(const std::wstring& file, const wchar_t* sec, const wchar_t* key, const wchar_t* def) {
    std::vector<wchar_t> buf(4096);
    GetPrivateProfileStringW(sec, key, def, buf.data(), static_cast<DWORD>(buf.size()), file.c_str());
    return buf.data();
}

int ReadInt(const std::wstring& file, const wchar_t* sec, const wchar_t* key, int def) {
    return static_cast<int>(GetPrivateProfileIntW(sec, key, def, file.c_str()));
}

bool ReadBool(const std::wstring& file, const wchar_t* sec, const wchar_t* key, bool def) {
    return ReadInt(file, sec, key, def ? 1 : 0) != 0;
}

// The settings are built in memory and written in one go, so a save is one small file write
// instead of a rewrite of the whole file per key.
struct IniOut {
    std::vector<std::pair<std::wstring, std::vector<std::pair<std::wstring, std::wstring>>>> sections;

    void Set(const wchar_t* sec, const wchar_t* key, std::wstring v) {
        // A line break would end the value early and turn the rest into a stray line.
        for (auto& ch : v)
            if (ch == L'\r' || ch == L'\n') ch = L' ';
        for (auto& s : sections)
            if (s.first == sec) {
                for (auto& kv : s.second)
                    if (kv.first == key) {
                        kv.second = std::move(v);
                        return;
                    }
                s.second.emplace_back(key, std::move(v));
                return;
            }
        sections.push_back({sec, {{key, std::move(v)}}});
    }

    std::wstring Text() const {
        std::wstring out;
        for (const auto& s : sections) {
            out += L"[" + s.first + L"]\r\n";
            for (const auto& kv : s.second) out += kv.first + L"=" + kv.second + L"\r\n";
            out += L"\r\n";
        }
        return out;
    }
};

void WriteStr(IniOut& ini, const wchar_t* sec, const wchar_t* key, const std::wstring& v) { ini.Set(sec, key, v); }

void WriteInt(IniOut& ini, const wchar_t* sec, const wchar_t* key, int v) { ini.Set(sec, key, std::to_wstring(v)); }

void WriteBool(IniOut& ini, const wchar_t* sec, const wchar_t* key, bool v) { ini.Set(sec, key, v ? L"1" : L"0"); }

// Writes UTF-16 text with a byte-order mark (the profile APIs read Unicode only with one) and
// makes sure it is on the disk before returning.
bool WriteWholeFile(const std::wstring& p, const std::wstring& text) {
    HANDLE f = CreateFileW(p.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    const WORD bom = 0xFEFF;
    DWORD written = 0;
    bool ok = WriteFile(f, &bom, sizeof(bom), &written, nullptr) && written == sizeof(bom);
    const DWORD bytes = static_cast<DWORD>(text.size() * sizeof(wchar_t));
    ok = ok && WriteFile(f, text.data(), bytes, &written, nullptr) && written == bytes;
    ok = ok && FlushFileBuffers(f);
    CloseHandle(f);
    return ok;
}

// A settings file is good if it starts with the byte-order mark and has its first section.
bool LooksWhole(const std::wstring& p) {
    HANDLE f = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size = {};
    GetFileSizeEx(f, &size);
    bool ok = false;
    if (size.QuadPart >= 4 && size.QuadPart < 4 * 1024 * 1024) {
        std::wstring buf(static_cast<size_t>(size.QuadPart / 2), L'\0');
        DWORD read = 0;
        if (ReadFile(f, &buf[0], static_cast<DWORD>(buf.size() * 2), &read, nullptr) && read >= 4)
            ok = buf[0] == 0xFEFF && buf.find(L"[General]") != std::wstring::npos;
    }
    CloseHandle(f);
    return ok;
}

std::wstring EdgePath() {
    wchar_t buf[MAX_PATH] = {};
    DWORD size = sizeof(buf);
    const wchar_t* key = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App Paths\\msedge.exe";
    if (RegGetValueW(HKEY_LOCAL_MACHINE, key, nullptr, RRF_RT_REG_SZ, nullptr, buf, &size) == ERROR_SUCCESS &&
        FileExists(buf))
        return buf;
    return L"";
}

int Clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

std::vector<std::wstring> ReadPinned(const std::wstring& file) {
    std::vector<std::wstring> out;
    const int count = ReadInt(file, L"Pinned", L"Count", 0);
    for (int i = 1; i <= count && i <= 200; ++i) {
        std::wstring key = L"Item" + std::to_wstring(i);
        std::wstring v = ReadStr(file, L"Pinned", key.c_str(), L"");
        if (!v.empty()) out.push_back(v);
    }
    return out;
}

} // namespace

namespace {
// 12- or 24-hour clock as the Windows region setting has it ("H" = 24-hour).
bool LocaleUses24h() {
    wchar_t f[80] = {};
    if (!GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_STIMEFORMAT, f, 80)) return true;
    return wcschr(f, L'H') != nullptr;
}
} // namespace

void Config::Load() {
    path = mc::DataDir() + L"\\macclone.ini";
    Recover(path);
    const bool firstRun = !FileExists(path);

    indonesian = ReadBool(path, L"General", L"Indonesian", false);
    theme = Clampi(ReadInt(path, L"General", L"Theme", 0), 0, 2);
    hideTaskbar = ReadBool(path, L"General", L"HideTaskbar", true);
    firstRunDone = ReadBool(path, L"General", L"FirstRunDone", false);
    reduceMotion = ReadBool(path, L"General", L"ReduceMotion", false);
    accent = Clampi(ReadInt(path, L"General", L"Accent", 0), 0, 8);
    hideInFullscreen = ReadBool(path, L"General", L"HideInFullscreen", false);
    hideInGames = ReadBool(path, L"General", L"HideInGames", true);

    modMenuBar = ReadBool(path, L"Modules", L"MenuBar", true);
    modDock = ReadBool(path, L"Modules", L"Dock", true);
    modControlCenter = ReadBool(path, L"Modules", L"ControlCenter", true);
    modLauncher = ReadBool(path, L"Modules", L"Launcher", true);
    uiFont = ReadStr(path, L"Look", L"Font", L"Inter");
    modNotifications = ReadBool(path, L"Modules", L"Notifications", true);
    notifyOtherApps = ReadBool(path, L"Notifications", L"OtherApps", true);
    hideWindowsBanners = ReadBool(path, L"Notifications", L"HideWindowsBanners", false);
    modHotCorners = ReadBool(path, L"Modules", L"HotCorners", false);
    modPerfOverlay = ReadBool(path, L"Modules", L"PerformanceOverlay", false);
    chatOpencode = ReadStr(path, L"MacChat", L"Opencode", L"");
    updateAutoCheck = ReadBool(path, L"Update", L"AutoCheck", true);
    updateSkip = ReadStr(path, L"Update", L"Skip", L"");
    updateFeed = ReadStr(path, L"Update", L"Feed", L"");
    {
        const wchar_t* keys[4] = {L"TopLeft", L"TopRight", L"BottomLeft", L"BottomRight"};
        const int defs[4] = {1, 2, 3, 4};
        const wchar_t* mods[4] = {L"TopLeftKey", L"TopRightKey", L"BottomLeftKey", L"BottomRightKey"};
        for (int i = 0; i < 4; ++i) {
            hotCorner[i] = Clampi(ReadInt(path, L"HotCorners", keys[i], defs[i]), 0, kHotCornerActions - 1);
            hotCornerMod[i] = Clampi(ReadInt(path, L"HotCorners", mods[i], 0), 0, 3);
        }
    }
    glass = Clampi(ReadInt(path, L"Glass", L"Mode", 0), 0, 2);
    showInRecordings = ReadBool(path, L"Glass", L"ShowInRecordings", false);
    blur = Clampi(ReadInt(path, L"Glass", L"Blur", 28), 4, 60);
    tint = Clampi(ReadInt(path, L"Glass", L"Tint", 45), 0, 100);

    iconSize = Clampi(ReadInt(path, L"Dock", L"IconSize", 40), 24, 96);
    magnify = ReadBool(path, L"Dock", L"Magnification", true);
    maxIconSize = Clampi(ReadInt(path, L"Dock", L"MaxIconSize", 68), iconSize, 128);
    autoHide = ReadBool(path, L"Dock", L"AutoHide", false);
    bounce = ReadBool(path, L"Dock", L"Bounce", true);
    badges = ReadBool(path, L"Dock", L"Badges", true);
    showApps = ReadBool(path, L"Dock", L"ShowApps", true);
    showDownloads = ReadBool(path, L"Dock", L"ShowDownloads", true);
    showTrash = ReadBool(path, L"Dock", L"ShowTrash", true);
    clickToMinimize = ReadBool(path, L"Dock", L"ClickFrontAppToMinimize", true);
    reserveSpace = ReadBool(path, L"Dock", L"ReserveSpace", true);
    dockBg = Clampi(ReadInt(path, L"Dock", L"Background", 0), 0, 2);
    dockGif = ReadStr(path, L"Dock", L"BackgroundGif", L"");
    dockAnim = Clampi(ReadInt(path, L"Dock", L"BackgroundAnimation", 0), 0, 4);
    dockBgOpacity = Clampi(ReadInt(path, L"Dock", L"BackgroundOpacity", 70), 10, 100);
    dockBgFps = Clampi(ReadInt(path, L"Dock", L"BackgroundFps", 24), 12, 30);
    dockBgPauseOnBattery = ReadBool(path, L"Dock", L"BackgroundPauseOnBattery", true);

    clock24 = ReadBool(path, L"MenuBar", L"Clock24", LocaleUses24h());
    showSeconds = ReadBool(path, L"MenuBar", L"ShowSeconds", false);
    showDay = ReadBool(path, L"MenuBar", L"ShowDay", true);
    showDate = ReadBool(path, L"MenuBar", L"ShowDate", true);
    showBattery = ReadBool(path, L"MenuBar", L"ShowBattery", true);
    showWifi = ReadBool(path, L"MenuBar", L"ShowWifi", true);
    showVolume = ReadBool(path, L"MenuBar", L"ShowVolume", true);
    showNowPlaying = ReadBool(path, L"MenuBar", L"ShowNowPlaying", true);
    display = ReadStr(path, L"Look", L"Display", L"");
    trayIcons = ReadBool(path, L"MenuBar", L"TrayIcons", false);
    trayHidden.clear();
    {
        std::wstring list = ReadStr(path, L"MenuBar", L"TrayHidden", L"");
        size_t start = 0;
        while (start <= list.size()) {
            size_t end = list.find(L'|', start);
            if (end == std::wstring::npos) end = list.size();
            std::wstring item = list.substr(start, end - start);
            if (!item.empty()) trayHidden.push_back(item);
            start = end + 1;
        }
    }
    menuBarGlass = ReadBool(path, L"MenuBar", L"Glass", true);
    deviceHud = ReadBool(path, L"MenuBar", L"DeviceHud", true);
    island = ReadBool(path, L"MenuBar", L"Island", true);
    privacyDot = ReadBool(path, L"MenuBar", L"PrivacyDot", true);
    barStats = ReadBool(path, L"MenuBar", L"Stats", true);
    barStatsNet = ReadBool(path, L"MenuBar", L"StatsNetwork", false);

    launcherHotkey = Clampi(ReadInt(path, L"Launcher", L"Hotkey", 0), 0, 1);
    missionHotkey = Clampi(ReadInt(path, L"Mission", L"Hotkey", 1), 0, 3);
    calculator = ReadBool(path, L"Launcher", L"Calculator", true);
    spotlightFiles = ReadBool(path, L"Launcher", L"Files", true);
    switcher = ReadBool(path, L"Switcher", L"On", true);
    quickLook = ReadBool(path, L"QuickLook", L"On", true);
    stageManager = ReadBool(path, L"Stage", L"On", false);
    tileKeys = ReadBool(path, L"Tiling", L"Keys", true);
    liveText = ReadBool(path, L"LiveText", L"On", true);
    shotThumb = ReadBool(path, L"Screenshots", L"Thumbnail", true);
    scrollShot = ReadBool(path, L"Screenshots", L"Scrolling", true);
    colorPicker = ReadBool(path, L"ColorPicker", L"On", true);
    clipHistory = ReadBool(path, L"Clipboard", L"History", true);
    musicKeys = ReadBool(path, L"Music", L"Hotkeys", true);
    focusMode = Clampi(ReadInt(path, L"Focus", L"Mode", 0), 0, 4);
    focusUntil = std::max(0, ReadInt(path, L"Focus", L"Until", 0));
    focusAuto = ReadBool(path, L"Focus", L"Auto", false);
    focusPrevDnd = ReadBool(path, L"Focus", L"PrevDnd", false);
    sleepSchedule = ReadBool(path, L"Focus", L"SleepSchedule", false);
    sleepFrom = Clampi(ReadInt(path, L"Focus", L"SleepFrom", 23 * 60), 0, 1439);
    sleepTo = Clampi(ReadInt(path, L"Focus", L"SleepTo", 7 * 60), 0, 1439);
    dynWall = Clampi(ReadInt(path, L"Wallpaper", L"Dynamic", 0), 0, 2);
    dynWallFolder = ReadStr(path, L"Wallpaper", L"Folder", L"");
    calLink = ReadStr(path, L"Calendar", L"Link", L"");
    calHolidays = ReadBool(path, L"Calendar", L"Holidays", false);
    dynWallBefore = ReadStr(path, L"Wallpaper", L"Before", L"");
    widgets = ReadBool(path, L"Widgets", L"On", true);
    widgetsLeft = ReadBool(path, L"Widgets", L"Left", false);
    widgetClock = ReadBool(path, L"Widgets", L"Clock", true);
    widgetCalendar = ReadBool(path, L"Widgets", L"Calendar", true);
    widgetBatteries = ReadBool(path, L"Widgets", L"Batteries", true);
    widgetMusic = ReadBool(path, L"Widgets", L"Music", true);

    winAnim = ReadBool(path, L"WindowAnimation", L"Enabled", false);
    winAnimWarned = ReadBool(path, L"WindowAnimation", L"Warned", false);
    if (!winAnimWarned) winAnim = false;
    winAnimEffect = Clampi(ReadInt(path, L"WindowAnimation", L"Effect", 0), 0, 1);
    winAnimExclude.clear();
    {
        std::wstring list = ReadStr(path, L"WindowAnimation", L"Exclude", L"");
        size_t start = 0;
        while (start <= list.size()) {
            size_t end = list.find(L'|', start);
            if (end == std::wstring::npos) end = list.size();
            std::wstring item = mc::ToLower(list.substr(start, end - start));
            if (!item.empty()) winAnimExclude.push_back(item);
            start = end + 1;
        }
    }
    watchdog = ReadBool(path, L"Recovery", L"Watchdog", true);

    pinned = ReadPinned(path);

    if (firstRun) {
        // Bring over the apps pinned in MacDock (version 1), if it was used.
        wchar_t buf[MAX_PATH] = {};
        GetEnvironmentVariableW(L"APPDATA", buf, MAX_PATH);
        const std::wstring old = std::wstring(buf) + L"\\MacDock\\dock.ini";
        if (FileExists(old)) pinned = ReadPinned(old);
        if (pinned.empty()) {
            wchar_t win[MAX_PATH] = {};
            GetWindowsDirectoryW(win, MAX_PATH);
            pinned.push_back(std::wstring(win) + L"\\explorer.exe");
            std::wstring edge = EdgePath();
            if (!edge.empty()) pinned.push_back(edge);
        }
        Save();
    }
    mc::SetIndonesian(indonesian);
}

bool Config::Recover(const std::wstring& file) {
    const std::wstring tmp = file + L".tmp", bak = file + L".bak";
    DeleteFileW(tmp.c_str()); // a save that never finished
    if (LooksWhole(file) || !LooksWhole(bak)) return false;
    if (!CopyFileW(bak.c_str(), file.c_str(), FALSE)) return false;
    mc::Log(L"Settings file was damaged; restored the last good copy");
    return true;
}

bool Config::Save() const {
    IniOut ini; // filled below, then written to disk in one go
    WriteBool(ini, L"General", L"Indonesian", indonesian);
    WriteInt(ini, L"General", L"Theme", theme);
    WriteBool(ini, L"General", L"HideTaskbar", hideTaskbar);
    WriteBool(ini, L"General", L"FirstRunDone", firstRunDone);
    WriteBool(ini, L"General", L"ReduceMotion", reduceMotion);
    WriteInt(ini, L"General", L"Accent", accent);
    WriteBool(ini, L"General", L"HideInFullscreen", hideInFullscreen);
    WriteBool(ini, L"General", L"HideInGames", hideInGames);

    WriteBool(ini, L"Modules", L"MenuBar", modMenuBar);
    WriteBool(ini, L"Modules", L"Dock", modDock);
    WriteBool(ini, L"Modules", L"ControlCenter", modControlCenter);
    WriteBool(ini, L"Modules", L"Launcher", modLauncher);
    WriteStr(ini, L"Look", L"Font", uiFont);
    WriteBool(ini, L"Modules", L"Notifications", modNotifications);
    WriteBool(ini, L"Notifications", L"OtherApps", notifyOtherApps);
    WriteBool(ini, L"Notifications", L"HideWindowsBanners", hideWindowsBanners);
    WriteBool(ini, L"Modules", L"HotCorners", modHotCorners);
    WriteBool(ini, L"Modules", L"PerformanceOverlay", modPerfOverlay);
    WriteStr(ini, L"MacChat", L"Opencode", chatOpencode);
    WriteBool(ini, L"Update", L"AutoCheck", updateAutoCheck);
    WriteStr(ini, L"Update", L"Skip", updateSkip);
    WriteStr(ini, L"Update", L"Feed", updateFeed);
    {
        const wchar_t* keys[4] = {L"TopLeft", L"TopRight", L"BottomLeft", L"BottomRight"};
        const wchar_t* mods[4] = {L"TopLeftKey", L"TopRightKey", L"BottomLeftKey", L"BottomRightKey"};
        for (int i = 0; i < 4; ++i) {
            WriteInt(ini, L"HotCorners", keys[i], hotCorner[i]);
            WriteInt(ini, L"HotCorners", mods[i], hotCornerMod[i]);
        }
    }
    WriteInt(ini, L"Glass", L"Mode", glass);
    WriteBool(ini, L"Glass", L"ShowInRecordings", showInRecordings);
    WriteInt(ini, L"Glass", L"Blur", blur);
    WriteInt(ini, L"Glass", L"Tint", tint);

    WriteInt(ini, L"Dock", L"IconSize", iconSize);
    WriteBool(ini, L"Dock", L"Magnification", magnify);
    WriteInt(ini, L"Dock", L"MaxIconSize", maxIconSize);
    WriteBool(ini, L"Dock", L"AutoHide", autoHide);
    WriteBool(ini, L"Dock", L"Bounce", bounce);
    WriteBool(ini, L"Dock", L"Badges", badges);
    WriteBool(ini, L"Dock", L"ShowApps", showApps);
    WriteBool(ini, L"Dock", L"ShowDownloads", showDownloads);
    WriteBool(ini, L"Dock", L"ShowTrash", showTrash);
    WriteBool(ini, L"Dock", L"ClickFrontAppToMinimize", clickToMinimize);
    WriteBool(ini, L"Dock", L"ReserveSpace", reserveSpace);
    WriteInt(ini, L"Dock", L"Background", dockBg);
    WriteStr(ini, L"Dock", L"BackgroundGif", dockGif);
    WriteInt(ini, L"Dock", L"BackgroundAnimation", dockAnim);
    WriteInt(ini, L"Dock", L"BackgroundOpacity", dockBgOpacity);
    WriteInt(ini, L"Dock", L"BackgroundFps", dockBgFps);
    WriteBool(ini, L"Dock", L"BackgroundPauseOnBattery", dockBgPauseOnBattery);

    WriteBool(ini, L"MenuBar", L"Clock24", clock24);
    WriteBool(ini, L"MenuBar", L"ShowSeconds", showSeconds);
    WriteBool(ini, L"MenuBar", L"ShowDay", showDay);
    WriteBool(ini, L"MenuBar", L"ShowDate", showDate);
    WriteBool(ini, L"MenuBar", L"ShowBattery", showBattery);
    WriteBool(ini, L"MenuBar", L"ShowWifi", showWifi);
    WriteBool(ini, L"MenuBar", L"ShowVolume", showVolume);
    WriteBool(ini, L"MenuBar", L"ShowNowPlaying", showNowPlaying);
    WriteStr(ini, L"Look", L"Display", display);
    WriteBool(ini, L"MenuBar", L"TrayIcons", trayIcons);
    {
        std::wstring list;
        for (const auto& e : trayHidden) {
            if (!list.empty()) list += L"|";
            list += e;
        }
        WriteStr(ini, L"MenuBar", L"TrayHidden", list);
    }
    WriteBool(ini, L"MenuBar", L"Glass", menuBarGlass);
    WriteBool(ini, L"MenuBar", L"DeviceHud", deviceHud);
    WriteBool(ini, L"MenuBar", L"Island", island);
    WriteBool(ini, L"MenuBar", L"PrivacyDot", privacyDot);
    WriteBool(ini, L"MenuBar", L"Stats", barStats);
    WriteBool(ini, L"MenuBar", L"StatsNetwork", barStatsNet);

    WriteInt(ini, L"Launcher", L"Hotkey", launcherHotkey);
    WriteInt(ini, L"Mission", L"Hotkey", missionHotkey);
    WriteBool(ini, L"Launcher", L"Calculator", calculator);
    WriteBool(ini, L"Launcher", L"Files", spotlightFiles);
    WriteBool(ini, L"Switcher", L"On", switcher);
    WriteBool(ini, L"QuickLook", L"On", quickLook);
    WriteBool(ini, L"Stage", L"On", stageManager);
    WriteBool(ini, L"Tiling", L"Keys", tileKeys);
    WriteBool(ini, L"LiveText", L"On", liveText);
    WriteBool(ini, L"Screenshots", L"Thumbnail", shotThumb);
    WriteBool(ini, L"Screenshots", L"Scrolling", scrollShot);
    WriteBool(ini, L"ColorPicker", L"On", colorPicker);
    WriteBool(ini, L"Clipboard", L"History", clipHistory);
    WriteBool(ini, L"Music", L"Hotkeys", musicKeys);
    WriteInt(ini, L"Focus", L"Mode", focusMode);
    WriteInt(ini, L"Focus", L"Until", focusUntil);
    WriteBool(ini, L"Focus", L"Auto", focusAuto);
    WriteBool(ini, L"Focus", L"PrevDnd", focusPrevDnd);
    WriteBool(ini, L"Focus", L"SleepSchedule", sleepSchedule);
    WriteInt(ini, L"Focus", L"SleepFrom", sleepFrom);
    WriteInt(ini, L"Focus", L"SleepTo", sleepTo);
    WriteInt(ini, L"Wallpaper", L"Dynamic", dynWall);
    WriteStr(ini, L"Wallpaper", L"Folder", dynWallFolder);
    WriteStr(ini, L"Calendar", L"Link", calLink);
    WriteBool(ini, L"Calendar", L"Holidays", calHolidays);
    WriteStr(ini, L"Wallpaper", L"Before", dynWallBefore);
    WriteBool(ini, L"Widgets", L"On", widgets);
    WriteBool(ini, L"Widgets", L"Left", widgetsLeft);
    WriteBool(ini, L"Widgets", L"Clock", widgetClock);
    WriteBool(ini, L"Widgets", L"Calendar", widgetCalendar);
    WriteBool(ini, L"Widgets", L"Batteries", widgetBatteries);
    WriteBool(ini, L"Widgets", L"Music", widgetMusic);

    WriteBool(ini, L"WindowAnimation", L"Enabled", winAnim);
    WriteBool(ini, L"WindowAnimation", L"Warned", winAnimWarned);
    WriteInt(ini, L"WindowAnimation", L"Effect", winAnimEffect);
    {
        std::wstring list;
        for (const auto& e : winAnimExclude) {
            if (!list.empty()) list += L"|";
            list += e;
        }
        WriteStr(ini, L"WindowAnimation", L"Exclude", list);
    }
    WriteBool(ini, L"Recovery", L"Watchdog", watchdog);

    WriteInt(ini, L"Pinned", L"Count", static_cast<int>(pinned.size()));
    for (size_t i = 0; i < pinned.size(); ++i) {
        std::wstring key = L"Item" + std::to_wstring(i + 1);
        WriteStr(ini, L"Pinned", key.c_str(), pinned[i]);
    }

    const std::wstring text = ini.Text();
    const std::wstring& file = path;
    if (text == lastSaved_ && LooksWhole(file)) return true;
    const std::wstring tmp = file + L".tmp", bak = file + L".bak";
    if (!WriteWholeFile(tmp, text)) {
        DeleteFileW(tmp.c_str());
        mc::Log(L"Settings: could not write %s (error %lu)", tmp.c_str(), GetLastError());
        return false;
    }
    bool swapped = false;
    if (LooksWhole(file)) {
        // Keeps the old file as the backup and swaps the new one in, in one step.
        swapped = ReplaceFileW(file.c_str(), tmp.c_str(), bak.c_str(), REPLACEFILE_IGNORE_MERGE_ERRORS, nullptr,
                               nullptr) != FALSE;
        if (!swapped) CopyFileW(file.c_str(), bak.c_str(), FALSE);
    }
    if (!swapped)
        swapped = MoveFileExW(tmp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
    if (!swapped) {
        DeleteFileW(tmp.c_str());
        mc::Log(L"Settings: could not replace %s (error %lu)", file.c_str(), GetLastError());
        return false;
    }
    lastSaved_ = text;
    return true;
}

namespace startup {

namespace {
const wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
const wchar_t kValue[] = L"MacClone";
} // namespace

bool IsEnabled() {
    wchar_t buf[1024] = {};
    DWORD size = sizeof(buf);
    return RegGetValueW(HKEY_CURRENT_USER, kRunKey, kValue, RRF_RT_REG_SZ, nullptr, buf, &size) == ERROR_SUCCESS &&
           buf[0] != 0;
}

void Set(bool enabled, const std::wstring& exe) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) !=
        ERROR_SUCCESS)
        return;
    if (enabled) {
        const std::wstring cmd = L"\"" + exe + L"\" --autostart";
        RegSetValueExW(key, kValue, 0, REG_SZ, reinterpret_cast<const BYTE*>(cmd.c_str()),
                       static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t)));
    } else {
        RegDeleteValueW(key, kValue);
    }
    RegCloseKey(key);
}

} // namespace startup
