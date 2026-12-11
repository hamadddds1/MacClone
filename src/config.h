// Settings stored in %APPDATA%\MacClone\macclone.ini (UTF-16, so any path works).
#pragma once
#include "common.h"

// Hot corner actions (Config::hotCorner): 0 nothing, 1 Apps grid, 2 Control Center, 3 desktop,
// 4 lock, 5 notifications, 6 Mission Control, 7 screen off, 8 Spotlight, 9 clipboard history,
// 10 Do Not Disturb on/off, 11 screenshot, 12 Live Text, 13 Stage Manager on/off, 14 screen saver.
constexpr int kHotCornerActions = 15;

struct Config {
    // General
    bool indonesian = false;
    int theme = 0;               // 0 auto (follow Windows), 1 light, 2 dark
    bool hideTaskbar = true;     // hide the Windows taskbar while MacClone runs
    bool firstRunDone = false;   // the intro has been finished once
    bool reduceMotion = false;
    std::wstring uiFont = L"Inter"; // interface font: "Inter" (bundled), "" = Windows' Segoe UI, or an installed family
    int accent = 0;              // theme color: 0 blue 1 purple 2 pink 3 red 4 orange 5 yellow 6 green 7 graphite 8 from the wallpaper
    // Full screen: the dock and menu bar stay on top of maximized and full-screen apps (like the
    // Windows taskbar). Games are detected separately.
    bool hideInFullscreen = false; // hide for every full-screen app
    bool hideInGames = true;       // hide while a game runs full screen

    // Modules: every feature can be switched off; a module that is off isn't created at all.
    bool modMenuBar = true;
    bool modDock = true;
    bool modControlCenter = true;
    bool modLauncher = true;
    bool modNotifications = true;   // MacClone's banners and notification list
    bool notifyOtherApps = true;    // also show notifications other apps send to Windows (Discord…)
    bool hideWindowsBanners = false; // turn Windows' own banners off while MacClone runs
    bool modHotCorners = false;
    bool modPerfOverlay = false;    // FPS / frame time / CPU / RAM in a corner
    int hotCorner[4] = {1, 2, 3, 4}; // top-left, top-right, bottom-left, bottom-right; see HotCornerAction
    int hotCornerMod[4] = {0, 0, 0, 0}; // a key to hold for that corner: 0 none, 1 Ctrl, 2 Alt, 3 Shift
    // Glass
    int glass = 0;               // 0 live blur of what is behind, 1 wallpaper blur, 2 solid
    // Live glass keeps MacClone out of screen captures (or it would blur itself). Screenshot keys
    // show it for a moment anyway; with this on, screen recorders see it too (Live glass then
    // blurs the wallpaper).
    bool showInRecordings = false;
    int blur = 28;               // blur strength (DIPs)
    int tint = 45;               // how strongly the glass is tinted, 0..100

    // Dock
    int iconSize = 40;           // DIPs when not magnified
    bool magnify = true;
    int maxIconSize = 68;        // DIPs under the pointer when magnified
    bool autoHide = false;
    bool bounce = true;
    bool badges = true;          // red unread counts on dock icons
    bool showApps = true;        // the Apps (launcher) icon at the start
    bool showDownloads = true;   // the Downloads folder before the Trash
    bool showTrash = true;
    bool clickToMinimize = true;
    bool reserveSpace = true;    // maximized windows stop above the dock
    std::vector<std::wstring> pinned;
    // Dock background: 0 glass only, 1 an animated GIF the user picked, 2 a built-in animation.
    int dockBg = 0;
    std::wstring dockGif;        // path of the GIF
    int dockAnim = 0;            // built-in: 0 ASCII rain, 1 ASCII waves, 2 stars, 3 aurora, 4 ASCII fire
    int dockBgOpacity = 70;      // 0..100
    int dockBgFps = 24;          // frame cap: 12, 24 or 30
    bool dockBgPauseOnBattery = true; // pause on battery saver

    // Menu bar
    bool clock24 = true;
    bool showSeconds = false;
    bool showDay = true;
    bool showDate = true;
    bool showBattery = true;
    bool showWifi = true;
    bool showVolume = true;
    std::wstring display;        // the screen for the dock and menu bar (\\.\DISPLAY2...); empty: the main one
    bool showNowPlaying = true;  // a music icon while something plays; opens the music popup
    bool trayIcons = false;      // other apps' tray icons in the menu bar (tray.h); experimental
    std::vector<std::wstring> trayHidden; // tray icon keys moved behind the arrow
    bool menuBarGlass = true;    // false: fully see-through like macOS Tahoe
    bool barStats = true;        // CPU and memory in the menu bar
    bool barStatsNet = false;    // and the network speed
    bool privacyDot = true;      // a dot in the menu bar while an app uses the camera or microphone
    bool island = true;          // Dynamic Island: a black pill at the top for music and moments of news
    bool deviceHud = true;       // a card when headphones or other Bluetooth devices connect

    // Launcher
    int launcherHotkey = 0;      // 0 Alt+Space, 1 Ctrl+Space
    int missionHotkey = 1;       // Mission Control: 0 off, 1 Ctrl+Alt+Up, 2 F3, 3 Ctrl+Up
    bool calculator = true;
    bool switcher = true;        // Mac-style Alt+Tab (big app icons); games keep Windows' own
    bool quickLook = true;       // Space in File Explorer previews the selected file
    bool stageManager = false;
    bool tileKeys = true;        // Ctrl+Alt+Left/Right/Enter/Down tile the window in front
    bool clipHistory = true;     // Win+Alt+V: everything copied lately, kept in memory only
    bool musicKeys = true;
    bool scrollShot = true;      // Win+Alt+S: drag over a window part, it scrolls and becomes one tall screenshot
    bool colorPicker = true;     // Win+Shift+C: pick any pixel on the screen, its color is copied       // Ctrl+Alt+Space play/pause, Ctrl+Alt+, back, Ctrl+Alt+. next
    // Focus (focus.h): the one that's on (0 off), when it ends (unix time, 0 = until turned off),
    // whether it came on by the Sleep schedule, and whether Windows' own Do Not Disturb was on before.
    int focusMode = 0;
    int focusUntil = 0;
    bool focusAuto = false;
    bool focusPrevDnd = false;
    bool sleepSchedule = false;  // Sleep Focus at night by itself
    int sleepFrom = 23 * 60, sleepTo = 7 * 60;  // minutes after midnight
    // Dynamic wallpaper (wall.h): 0 off, 1 built-in sky, 2 a folder of pictures through the day.
    // dynWallBefore is the wallpaper that was up before, put back when it is turned off.
    int dynWall = 0;
    std::wstring dynWallFolder;
    std::wstring calLink;        // a calendar's iCal (.ics) link, shown in the menu bar calendar
    bool calHolidays = false;    // Indonesian public holidays in the calendar
    std::wstring dynWallBefore;
    bool shotThumb = true;       // a small picture of each new screenshot slides into the corner
    bool liveText = true;        // Win+Shift+T: drag over the screen to copy the text in it
    bool widgets = true;         // clock, calendar, batteries and music on the desktop
    bool widgetsLeft = false;    // in the top-left corner instead of the top-right
    bool widgetClock = true, widgetCalendar = true, widgetBatteries = true, widgetMusic = true;   // one app in front, recent apps in a strip on the left
    bool spotlightFiles = true;  // the search also finds files in the user's folders

    // Window animations (off until the user turns them on after a warning)
    bool winAnim = false;
    bool winAnimWarned = false;  // the warning was shown and accepted once
    int winAnimEffect = 0;       // 0 genie, 1 scale
    std::vector<std::wstring> winAnimExclude; // exe names, lower case

    // MacChat: the opencode program picked with "Choose opencode…" (empty: MacChat looks for it).
    std::wstring chatOpencode;

    // Software update: look for a new version on GitHub at start and every 6 hours.
    bool updateAutoCheck = true;
    std::wstring updateSkip;     // a version the user chose to skip
    std::wstring updateFeed;     // another feed (a URL or a local JSON file), for testing; empty: GitHub

    // Recovery
    bool watchdog = true;        // restart MacClone after a crash

    std::wstring path;

    void Load();
    // Writes the whole file to macclone.ini.tmp, flushes it to disk, then swaps it in, keeping the
    // previous file as macclone.ini.bak. A crash or power cut mid-save leaves the old file whole.
    // Returns false if the file could not be written.
    bool Save() const;

    // If the settings file is missing, empty or cut short but the backup is good, puts the backup
    // back. Returns true if it did.
    static bool Recover(const std::wstring& file);

private:
    mutable std::wstring lastSaved_; // skip the disk when nothing changed
};

namespace startup {
// The "start with Windows" entry under HKCU\...\Run.
bool IsEnabled();
void Set(bool enabled, const std::wstring& exe);
} // namespace startup
