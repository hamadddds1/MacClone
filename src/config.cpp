#include "config.h"

#include <shlobj.h>

namespace {

bool FileExists(const std::wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }

// The profile APIs only write Unicode if the file already starts with a UTF-16 BOM.
void EnsureUnicodeFile(const std::wstring& p) {
    if (FileExists(p)) return;
    HANDLE f = CreateFileW(p.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    const WORD bom = 0xFEFF;
    DWORD written = 0;
    WriteFile(f, &bom, sizeof(bom), &written, nullptr);
    CloseHandle(f);
}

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

void WriteStr(const std::wstring& file, const wchar_t* sec, const wchar_t* key, const std::wstring& v) {
    WritePrivateProfileStringW(sec, key, v.c_str(), file.c_str());
}

void WriteInt(const std::wstring& file, const wchar_t* sec, const wchar_t* key, int v) {
    WriteStr(file, sec, key, std::to_wstring(v));
}

void WriteBool(const std::wstring& file, const wchar_t* sec, const wchar_t* key, bool v) {
    WriteInt(file, sec, key, v ? 1 : 0);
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
    const bool firstRun = !FileExists(path);

    indonesian = ReadBool(path, L"General", L"Indonesian", false);
    theme = Clampi(ReadInt(path, L"General", L"Theme", 0), 0, 2);
    hideTaskbar = ReadBool(path, L"General", L"HideTaskbar", true);
    firstRunDone = ReadBool(path, L"General", L"FirstRunDone", false);
    reduceMotion = ReadBool(path, L"General", L"ReduceMotion", false);
    accent = Clampi(ReadInt(path, L"General", L"Accent", 0), 0, 7);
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
        for (int i = 0; i < 4; ++i) hotCorner[i] = Clampi(ReadInt(path, L"HotCorners", keys[i], defs[i]), 0, 7);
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

    launcherHotkey = Clampi(ReadInt(path, L"Launcher", L"Hotkey", 0), 0, 1);
    calculator = ReadBool(path, L"Launcher", L"Calculator", true);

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

void Config::Save() const {
    EnsureUnicodeFile(path);
    WriteBool(path, L"General", L"Indonesian", indonesian);
    WriteInt(path, L"General", L"Theme", theme);
    WriteBool(path, L"General", L"HideTaskbar", hideTaskbar);
    WriteBool(path, L"General", L"FirstRunDone", firstRunDone);
    WriteBool(path, L"General", L"ReduceMotion", reduceMotion);
    WriteInt(path, L"General", L"Accent", accent);
    WriteBool(path, L"General", L"HideInFullscreen", hideInFullscreen);
    WriteBool(path, L"General", L"HideInGames", hideInGames);

    WriteBool(path, L"Modules", L"MenuBar", modMenuBar);
    WriteBool(path, L"Modules", L"Dock", modDock);
    WriteBool(path, L"Modules", L"ControlCenter", modControlCenter);
    WriteBool(path, L"Modules", L"Launcher", modLauncher);
    WriteStr(path, L"Look", L"Font", uiFont);
    WriteBool(path, L"Modules", L"Notifications", modNotifications);
    WriteBool(path, L"Notifications", L"OtherApps", notifyOtherApps);
    WriteBool(path, L"Notifications", L"HideWindowsBanners", hideWindowsBanners);
    WriteBool(path, L"Modules", L"HotCorners", modHotCorners);
    WriteBool(path, L"Modules", L"PerformanceOverlay", modPerfOverlay);
    WriteStr(path, L"MacChat", L"Opencode", chatOpencode);
    WriteBool(path, L"Update", L"AutoCheck", updateAutoCheck);
    WriteStr(path, L"Update", L"Skip", updateSkip);
    WriteStr(path, L"Update", L"Feed", updateFeed);
    {
        const wchar_t* keys[4] = {L"TopLeft", L"TopRight", L"BottomLeft", L"BottomRight"};
        for (int i = 0; i < 4; ++i) WriteInt(path, L"HotCorners", keys[i], hotCorner[i]);
    }
    WriteInt(path, L"Glass", L"Mode", glass);
    WriteBool(path, L"Glass", L"ShowInRecordings", showInRecordings);
    WriteInt(path, L"Glass", L"Blur", blur);
    WriteInt(path, L"Glass", L"Tint", tint);

    WriteInt(path, L"Dock", L"IconSize", iconSize);
    WriteBool(path, L"Dock", L"Magnification", magnify);
    WriteInt(path, L"Dock", L"MaxIconSize", maxIconSize);
    WriteBool(path, L"Dock", L"AutoHide", autoHide);
    WriteBool(path, L"Dock", L"Bounce", bounce);
    WriteBool(path, L"Dock", L"ShowApps", showApps);
    WriteBool(path, L"Dock", L"ShowDownloads", showDownloads);
    WriteBool(path, L"Dock", L"ShowTrash", showTrash);
    WriteBool(path, L"Dock", L"ClickFrontAppToMinimize", clickToMinimize);
    WriteBool(path, L"Dock", L"ReserveSpace", reserveSpace);
    WriteInt(path, L"Dock", L"Background", dockBg);
    WriteStr(path, L"Dock", L"BackgroundGif", dockGif);
    WriteInt(path, L"Dock", L"BackgroundAnimation", dockAnim);
    WriteInt(path, L"Dock", L"BackgroundOpacity", dockBgOpacity);
    WriteInt(path, L"Dock", L"BackgroundFps", dockBgFps);
    WriteBool(path, L"Dock", L"BackgroundPauseOnBattery", dockBgPauseOnBattery);

    WriteBool(path, L"MenuBar", L"Clock24", clock24);
    WriteBool(path, L"MenuBar", L"ShowSeconds", showSeconds);
    WriteBool(path, L"MenuBar", L"ShowDay", showDay);
    WriteBool(path, L"MenuBar", L"ShowDate", showDate);
    WriteBool(path, L"MenuBar", L"ShowBattery", showBattery);
    WriteBool(path, L"MenuBar", L"ShowWifi", showWifi);
    WriteBool(path, L"MenuBar", L"ShowVolume", showVolume);
    WriteBool(path, L"MenuBar", L"ShowNowPlaying", showNowPlaying);
    WriteStr(path, L"Look", L"Display", display);
    WriteBool(path, L"MenuBar", L"TrayIcons", trayIcons);
    {
        std::wstring list;
        for (const auto& e : trayHidden) {
            if (!list.empty()) list += L"|";
            list += e;
        }
        WriteStr(path, L"MenuBar", L"TrayHidden", list);
    }
    WriteBool(path, L"MenuBar", L"Glass", menuBarGlass);
    WriteBool(path, L"MenuBar", L"DeviceHud", deviceHud);

    WriteInt(path, L"Launcher", L"Hotkey", launcherHotkey);
    WriteBool(path, L"Launcher", L"Calculator", calculator);

    WriteBool(path, L"WindowAnimation", L"Enabled", winAnim);
    WriteBool(path, L"WindowAnimation", L"Warned", winAnimWarned);
    WriteInt(path, L"WindowAnimation", L"Effect", winAnimEffect);
    {
        std::wstring list;
        for (const auto& e : winAnimExclude) {
            if (!list.empty()) list += L"|";
            list += e;
        }
        WriteStr(path, L"WindowAnimation", L"Exclude", list);
    }
    WriteBool(path, L"Recovery", L"Watchdog", watchdog);

    WritePrivateProfileStringW(L"Pinned", nullptr, nullptr, path.c_str()); // clear the section
    WriteInt(path, L"Pinned", L"Count", static_cast<int>(pinned.size()));
    for (size_t i = 0; i < pinned.size(); ++i) {
        std::wstring key = L"Item" + std::to_wstring(i + 1);
        WriteStr(path, L"Pinned", key.c_str(), pinned[i]);
    }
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
