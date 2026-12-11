// The MacClone shell: owns every window, the settings, the glass and the frame loop.
#pragma once
#include "config.h"
#include "imm.h"
#include "menu.h"
#include "privacy.h"
#include "ical.h"

#include <memory>

class Dock;
class MenuBar;
class ControlCenter;
class CalendarPanel;
class Launcher;
class MissionControl;
class AppSwitcher;
class QuickLook;
class ScreenPicker;
class ShotThumb;
class ClipPanel;
namespace ocr {
struct Result;
}
namespace shot {
struct Ready;
class Watcher;
}
namespace wall {
class Dynamic;
}
class StageManager;
class DesktopWidgets;
class SettingsWindow;
class ChatWindow;
class MusicPanel;
class Intro;
class Banner;
class Alert;
class WinAnim;
class AppBarSlot;
class UpdateCard;
class DeviceHud;
class Island;
class Markup;

struct Notice {
    std::wstring title, body;
    std::wstring app;    // the app's name ("" for MacClone's own notices)
    std::wstring aumid;  // the app's id, groups its notices together
    IconPixels icon;     // may be empty
    SYSTEMTIME when = {};
    bool unread = true;  // counts on the app's dock badge until the app comes to the front
};

// Notices of one app, newest first, the way the Mac stacks them.
struct NoticeGroup {
    std::wstring key, app;
    std::vector<const Notice*> items; // newest first
};
// Groups notices by app, the app that notified last first.
std::vector<NoticeGroup> GroupNotices(const std::vector<Notice>& notes);
// True when a notice came from the app with this dock key ("aumid:<id>" or a lowercase exe
// path) and display name. Desktop apps notify under their own ids, so the name and the exe's
// file name count too.
bool NoticeIsFor(const Notice& n, const std::wstring& key, const std::wstring& name);

class App {
public:
    static App& Get();

    // Runs the shell until it quits. Returns the process exit code.
    int Run(const std::wstring& cmdLine);
    // For the installer and uninstaller: graphics, theme and glass only (no taskbar changes,
    // no hooks, nothing written to disk). RunTool runs the frame loop until Quit().
    bool InitTool(bool layered);
    int RunTool();
    // Ends the shell. code 0: normal quit (the watchdog ends too). 2: restart.
    void Quit(int code = 0);
    void ResetQuit() { quit_ = false; exitCode_ = 0; }

    Config& Cfg() { return cfg_; }
    void SaveConfig() { cfg_.Save(); }
    // Settings changed: re-apply them everywhere.
    void ApplyConfig();

    HWND Hwnd() const { return hwnd_; }
    bool Dark() const { return dark_; }
    bool Fullscreen() const { return fullscreen_; }
    // A game is running full screen in front (animations pause, hot corners rest).
    bool GameMode() const { return game_; }
    bool Locked() const { return locked_; } // Windows is locked or this session is not on screen
    // The shell's app bars heard that a full-screen app opened or closed.
    void OnFullscreenNotice() { CheckFullscreen(); }
    void RunHotCorner(int corner);
    void PokeHotCorner(int corner); // the pointer is in a corner that another MacClone window covers
    // The key a corner wants held (Settings > Hot Corners) is down, or it wants none.
    bool HotCornerKeyHeld(int corner) const;
    static bool HotCornerKeysOk(int need, bool ctrl, bool alt, bool shift);
    void ToggleMission();
    // Stage Manager on or off, saved.
    void SetStageManager(bool on);
    bool StageManagerOn() const { return cfg_.stageManager; }

    // Primary monitor and its full rectangle (pixels).
    HMONITOR Monitor() const { return monitor_; }
    RECT MonitorRect() const { return monRect_; }
    // The space left for app windows (pixels).
    RECT WorkRect() const;
    // Menu bar height in pixels on the primary monitor.
    int MenuBarHeight() const;
    float MonitorScale() const { return monScale_; }

    // The app window that was in front before MacClone took focus.
    HWND LastAppWindow() const { return lastApp_; }

    // Shared menu.
    MenuPopup& Menu() { return *menu_; }

    // Panels.
    void ToggleControlCenter();
    void ToggleCalendar();
    void ToggleLauncher(bool appsGrid = false);
    void OpenSettings(int page = -1);
    void OpenChat();
    // Live Text: freeze the screen, drag over some text, and it is copied (Win+Shift+T).
    void StartLiveText();
    // A music shortcut: 0 play/pause, 1 previous, 2 next. Goes to the app MacClone controls.
    void MusicKey(int which);
    // Scrolling screenshot (Win+Alt+S): drag over part of a window; it is scrolled and joined.
    void StartScrollShot();
    void OnScrollShot(IconPixels* px);
    // Colour picker (Win+Shift+C): click any pixel; its HEX code is copied.
    void StartColorPicker();
    bool OnColorPicked(COLORREF c); // copies its HEX code and says so
    // Static: "#1A2B3C" and "rgb(26, 43, 60)" for a colour.
    static std::wstring HexColor(COLORREF c);
    static std::wstring RgbColor(COLORREF c);
    // Blur parts of a screenshot before sharing it.
    void OpenMarkup(const std::wstring& path);
    Markup* MarkupPtr() { return markup_.get(); }
    // The frozen-screen picker (made on first use), shared by Live Text, screenshots and the colour picker.
    ScreenPicker* Picker();
    // The screenshot thumbnail in the corner (null when turned off).
    ShotThumb* Thumb() { return thumb_.get(); }
    // Clipboard history (Win+Alt+V); null when turned off.
    ClipPanel* Clip() { return clip_.get(); }
    void ToggleClip();
    // Focus (focus.h): turns one on for a span (focus::Span), or off with focus::kOff.
    void SetFocusMode(int mode, int span, bool automatic = false);
    int FocusMode() const { return cfg_.focusMode; }
    time_t FocusUntil() const { return static_cast<time_t>(cfg_.focusUntil); }
    void SetSleepSchedule(bool on);
    void OpenFocusPanel(); // Control Center, on its Focus page
    // Banners stay quiet (a Focus is on, or Windows' own Do Not Disturb).
    bool Quiet() const;
    int HeldNoticesForTest() const { return heldNotices_; }
    // The music popup, under the menu bar's music icon (or under Control Center).
    void ToggleMusic(bool fromControlCenter);
    bool MusicOpen() const;
    ChatWindow* Chat() { return chat_.get(); }
    // A screenshot key was pressed (Print Screen, Win+Shift+S): let screen captures see MacClone
    // for a few seconds, with the live glass picture held still meanwhile.
    void OnScreenshotKey();
    void OnShotKeyHeld();
    void UpdateWallGlassTimer();
    bool ScreenshotToolOpen() const;
    bool VisibleToCapture() const;
    void ShowIntro();
    // Software update: asks GitHub now and shows the update card with the answer.
    void CheckForUpdates();
    void CloseTransientPanels(Surface* except = nullptr);
    void Notify(const std::wstring& title, const std::wstring& body);
    // A short answer to something the user just did (Live Text copied): a banner only, not kept
    // in Notification Center, shown even with Do Not Disturb on.
    void Toast(const std::wstring& title, const std::wstring& body);
    // Notifications from other apps arrived (WM_MC_TOASTS).
    void OnToasts();
    // Hides or restores Windows' own banners to match the settings.
    void ApplyWindowsBanners();
    const std::vector<Notice>& Notices() const { return notices_; }
    void ClearNotices();
    void ClearNotices(const std::wstring& groupKey); // one app's notices
    // Unread notices of one app, for its dock badge.
    int UnreadFor(const std::wstring& key, const std::wstring& name) const;
    // Marks one app's notices read (it came to the front). Returns how many changed.
    int MarkRead(const std::wstring& key, const std::wstring& name);
    // Snapshots and the self-test: a notice as if another app had sent it.
    void AddTestNotice(const std::wstring& app, const std::wstring& aumid, const std::wstring& title, const std::wstring& body,
                       unsigned rgb);
    // A modal-looking alert with up to 3 buttons. onDone gets the index of the button pressed
    // (-1 if closed).
    void ShowAlert(const std::wstring& title, const std::wstring& body, std::vector<std::wstring> buttons,
                   std::function<void(int)> onDone, bool warning = false);

    // nullptr when that module is switched off.
    Dock* DockPtr() { return dock_.get(); }
    MenuBar* BarPtr() { return bar_.get(); }
    WinAnim* Anim() { return winanim_.get(); }
    DeviceHud* Hud() { return deviceHud_.get(); }
    Island* GetIsland() { return island_.get(); }
    void OnPrivacy();
    void UpdateWallpaperAccent(); // reads the wallpaper's color in the background when the accent follows it
    static std::vector<ical::Event> TestEvents();
    ical::Feed& CalFeed() { return calFeed_; }
    bool CalendarLinked() const { return !cfg_.calLink.empty() || cfg_.calHolidays; }

    // The glass needs to know which screen areas it must keep fresh.
    void GlassChanged() { glassDirty_ = true; }

    // The space reserved at the top and bottom of the screen changed.
    void UpdateReservedSpace();

    // Shows the Windows taskbar for a moment (tray icons).
    void PeekTray();

    // Settings actions.
    void ReindexApps();
    void RestoreTaskbarNow();
    void RunBenchmark();
    // The installer and uninstaller always use the dark look, whatever Windows uses.
    void ForceDark() {
        forceDark_ = true;
        UpdateTheme();
    }

private:
    static LRESULT CALLBACK Proc(HWND h, UINT m, WPARAM w, LPARAM l);
    LRESULT Handle(UINT m, WPARAM w, LPARAM l);
    bool Init(const std::wstring& cmdLine);
    void Shutdown();
    void Loop();
    void UpdateMonitor();
    // Screens changed, or Settings picked another: move everything to MacClone's screen.
    void ScreenChanged();
    // Windows was locked (or went to sleep) and is back: pick up what changed while away.
    void Woke(const wchar_t* why);
    // Gives memory back to Windows: GPU buffers of hidden windows, freed heap pages and the
    // working set. Runs when MacClone is idle (soon after start, after windows close, on lock).
    // Returns the working set in MB before and after.
    std::pair<double, double> TrimMemory(const wchar_t* why, bool force = false);
    void TrimSoon(UINT ms);
    void UpdateTheme();
    void UpdateGlassInterest();
    int EffectiveGlass() const;
    void UpdateCaptureVisibility();
    void OnRawInput(LPARAM l);
    bool shotVisible_ = false;
    bool rawKeys_ = false;
    // Screenshot thumbnail: a screenshot key starts a short wait for the shot. A file in the
    // screenshot folder wins; a picture that only reached the clipboard is saved there.
    void OnShotReady(shot::Ready* r);
    void OnClipboardChanged();
    void SavePendingShot();
    void CheckFocus(); // a Focus's time is up, or the Sleep schedule starts or ends
    int heldNotices_ = 0; // notices that came in quietly during this Focus
    // Dynamic wallpaper: shows the picture for now and sets a timer for the next one. Turning it
    // off puts the old wallpaper back.
    void ApplyDynamicWallpaper();
    std::unique_ptr<wall::Dynamic> wall_;
    int wallMode_ = -1;            // the mode last applied (-1 none yet this run)
    std::wstring wallFolder_;
    double shotKeyAt_ = -1000;
    IconPixels shotPending_;
    bool clipListen_ = false;
    void OnForeground(HWND h);
    void CheckFullscreen();
    void OnLiveTextRead(ocr::Result* r);
    void RegisterHotkeys();
    static void CALLBACK WinEventProc(HWINEVENTHOOK, DWORD ev, HWND h, LONG obj, LONG child, DWORD, DWORD);
    void ApplyModules();
    void HideTaskbar();
    void ShowTaskbar();
    void BenchFrame();
    void BenchStep();
    void BenchFinish();
    void IdleTestStep();
    void SnapshotStep();
    void SelfTestStep();
    void OnUpdate();
    void OnBluetooth();
    void ShowUpdateCard();
    bool updateWaiting_ = false; // an update was found while a game or full-screen app ran

    Config cfg_;
    HWND hwnd_ = nullptr;
    bool quit_ = false;
    int exitCode_ = 0;
    bool dark_ = true;
    bool tool_ = false;
    bool forceDark_ = false;
    bool fullscreen_ = false;
    bool locked_ = false;
    bool sessionNotify_ = false;
    ULONGLONG lastWoke_ = 0;
    ULONGLONG lastTrim_ = 0;
    int trims_ = 0;
    int wokeCount_ = 0; // for the self-test
    bool game_ = false;
    bool glassDirty_ = true;
    uint64_t glassSig_ = 0;
    bool endingSession_ = false;
    HMONITOR monitor_ = nullptr;
    RECT monRect_ = {};
    float monScale_ = 1.0f;
    HWND lastApp_ = nullptr;
    UINT taskbarCreated_ = 0;
    UINT shellHookMsg_ = 0;
    HPOWERNOTIFY powerNotify_ = nullptr, batteryNotify_ = nullptr, sourceNotify_ = nullptr;
    void OnPowerChanged();
    int powerEvents_ = 0;
    HWINEVENTHOOK fgHook_ = nullptr, showHook_ = nullptr;
    double lastFrame_ = 0;

    std::unique_ptr<MenuPopup> menu_;
    std::unique_ptr<Dock> dock_;
    std::unique_ptr<MenuBar> bar_;
    std::unique_ptr<ControlCenter> cc_;
    std::unique_ptr<CalendarPanel> cal_;
    std::unique_ptr<Launcher> launcher_;
    std::unique_ptr<MissionControl> mission_;
    std::unique_ptr<AppSwitcher> switcher_;
    std::unique_ptr<QuickLook> quicklook_;
    std::unique_ptr<ScreenPicker> picker_;
    std::unique_ptr<ShotThumb> thumb_;
    std::unique_ptr<Markup> markup_;
    std::unique_ptr<ClipPanel> clip_;
    std::unique_ptr<shot::Watcher> shotWatch_;
    std::unique_ptr<StageManager> stage_;
    std::unique_ptr<DesktopWidgets> widgets_;
    std::unique_ptr<SettingsWindow> settings_;
    std::unique_ptr<ChatWindow> chat_;
    std::unique_ptr<MusicPanel> music_; // made the first time it opens
    std::unique_ptr<Intro> intro_;
    std::unique_ptr<Banner> banner_;
    std::vector<std::unique_ptr<Alert>> alerts_;
    std::unique_ptr<WinAnim> winanim_;
    std::unique_ptr<AppBarSlot> topSlot_, bottomSlot_;
    std::unique_ptr<UpdateCard> updateCard_;
    std::unique_ptr<DeviceHud> deviceHud_;
    std::unique_ptr<Island> island_;
    std::vector<privacy::User> privacyWas_;
    ical::Feed calFeed_;
    bool wallAccentBusy_ = false;
    std::vector<Notice> notices_;
};

// The glass areas of a window, in screen pixels (for the live glass).
class GlassSource {
public:
    virtual ~GlassSource() = default;
    virtual void GlassRects(std::vector<RECT>& out) = 0;
};
