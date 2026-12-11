<div align="center">

<img src="docs/screenshots/icon.png" width="96" alt="MacClone icon">

# MacClone

**A macOS-inspired desktop for Windows 10 and 11.**
Dock, menu bar, Control Center, Dynamic Island, Spotlight and more, in one small C++ program.

[**Download MacCloneSetup.exe**](https://github.com/hamadddds1/MacClone/releases/latest) · Version 0.0.0.7 · Free · No admin needed

<img src="docs/screenshots/hero.jpg" alt="MacClone desktop with the Dynamic Island playing music and Control Center open">

</div>

MacClone replaces the Windows taskbar while it runs and gives it back the moment it stops. It
draws everything itself with Direct2D and DirectComposition, idles at about 0% CPU, and updates
itself from this page. Older release notes are in [CHANGELOG.md](CHANGELOG.md).

> "Mac" and "macOS" are trademarks of Apple Inc. MacClone is an independent project, not made by
> or affiliated with Apple. It uses no Apple icons, fonts, wallpapers or sounds: every icon and
> glyph is drawn in code (src/ui.cpp, src/dock.cpp, res/macclone.ico from tools/make_icons.py).

The pictures below come from MacClone's own test build. On your PC the glass blurs whatever is
behind it, so it looks softer than here.

## Menu bar and Control Center

<table>
<tr>
<td width="50%"><img src="docs/screenshots/control-center.jpg" alt="Control Center"><br><b>Control Center.</b> Wi-Fi, Bluetooth, Focus, Dark Mode, Night Light, Battery Saver, Airplane Mode, display, sound output and music.</td>
<td width="50%"><img src="docs/screenshots/calendar.jpg" alt="Calendar and notifications"><br><b>Calendar and notifications.</b> Your events from any iCal link, Indonesian holidays, and notifications grouped per app.</td>
</tr>
<tr>
<td><img src="docs/screenshots/bluetooth.jpg" alt="Bluetooth devices"><br><b>Bluetooth.</b> Connect or disconnect headphones in a tap, with an animated card when they join.</td>
<td><img src="docs/screenshots/focus.jpg" alt="Focus modes"><br><b>Focus.</b> Do Not Disturb, Work, Personal and Sleep, for an hour, until morning or until you turn it off.</td>
</tr>
</table>

The menu bar also shows CPU, memory and network speed, a green or orange dot while an app uses
your camera or microphone, and other apps' tray icons (Settings > Menu Bar). Its status icons
animate like the Mac's.

## Dynamic Island and music

<table>
<tr>
<td width="50%"><img src="docs/screenshots/dynamic-island.jpg" alt="Dynamic Island playing music"><br><b>Dynamic Island.</b> A music pill at the top; hover it for the player.</td>
<td width="50%"><img src="docs/screenshots/island-device.jpg" alt="Dynamic Island showing AirPods connected"><br><b>Device news.</b> Headphones, the charger and Focus changes show up in the island.</td>
</tr>
<tr>
<td><img src="docs/screenshots/music.jpg" alt="Music popup with app chips"><br><b>Music.</b> Follows the app that plays. With several playing, pick one. Ctrl+Alt+Space plays or pauses anywhere.</td>
<td><img src="docs/screenshots/widgets.jpg" alt="Desktop widgets"><br><b>Desktop widgets.</b> Clock, calendar, batteries and music, right on the desktop.</td>
</tr>
</table>

## Find, switch and arrange

<table>
<tr>
<td width="50%"><img src="docs/screenshots/spotlight.jpg" alt="Spotlight converting 10 km to miles"><br><b>Spotlight.</b> Alt+Space finds apps, files and Windows settings, runs commands and converts units.</td>
<td width="50%"><img src="docs/screenshots/app-switcher.jpg" alt="Mac-style app switcher"><br><b>App switcher.</b> Alt+Tab with big app icons, like the Mac.</td>
</tr>
<tr>
<td><img src="docs/screenshots/stage-manager.jpg" alt="Stage Manager"><br><b>Stage Manager.</b> One app in front, your recent apps in a strip on the left.</td>
<td><img src="docs/screenshots/quick-look.jpg" alt="Quick Look preview"><br><b>Quick Look.</b> Press Space on a file in File Explorer to preview it.</td>
</tr>
</table>

Mission Control (Ctrl+Alt+Up) shows every window side by side. Window tiling snaps to halves,
quarters, fill and center (Ctrl+Alt+arrows). Hot corners run more than a dozen actions, optionally only
while a key is held.

## Screenshots and clipboard

<table>
<tr>
<td width="50%"><img src="docs/screenshots/screenshot-markup.jpg" alt="Blurring part of a screenshot"><br><b>Blur parts.</b> Each screenshot slides in at the corner; its pencil lets you blur anything private.</td>
<td width="50%"><img src="docs/screenshots/clipboard.jpg" alt="Clipboard history"><br><b>Clipboard history.</b> Win+Alt+V shows what you copied lately; pick one to paste. Kept in memory only.</td>
</tr>
</table>

Win+Alt+S takes a scrolling screenshot of a long page. Win+Shift+C picks a color anywhere on
screen and copies its HEX code. Win+Shift+T copies the text in any part of the screen (Live Text).

## MacChat, Settings and updates

<table>
<tr>
<td width="50%"><img src="docs/screenshots/macchat.jpg" alt="MacChat"><br><b>MacChat.</b> Help > MacChat talks to opencode on your PC and keeps your chats.</td>
<td width="50%"><img src="docs/screenshots/settings.jpg" alt="Settings"><br><b>Settings.</b> Theme, accent color (or one taken from your wallpaper), glass, dock, menu bar and more.</td>
</tr>
<tr>
<td><img src="docs/screenshots/update.jpg" alt="Update card"><br><b>Updates itself.</b> A card tells you what's new; one click installs it.</td>
<td><img src="docs/screenshots/desktop.jpg" alt="Clean desktop with the built-in sky wallpaper"><br><b>Dynamic wallpaper.</b> A built-in sky that follows the clock, or a folder of your own pictures.</td>
</tr>
</table>

## Keyboard shortcuts

| Keys | What it does |
|---|---|
| Alt+Space (or Ctrl+Space) | Spotlight and the apps grid |
| Alt+Tab | App switcher |
| Ctrl+Alt+Up | Mission Control |
| Ctrl+Alt+Left / Right, Enter, Down | Half the screen, fill, previous size |
| Space in File Explorer | Quick Look |
| Win+Alt+V | Clipboard history |
| Win+Shift+T | Live Text: copy the text in part of the screen |
| Win+Alt+S | Scrolling screenshot |
| Win+Shift+C | Color picker |
| Ctrl+Alt+Space, Ctrl+Alt+comma, Ctrl+Alt+period | Play or pause, previous song, next song |
| Ctrl+Alt+Shift+M | Emergency stop: quits MacClone and brings the taskbar back |

Each shortcut can be turned off in Settings > Launcher. If another app already uses one, MacClone
leaves it to that app.

## What's new in 0.0.0.7

- **MacChat keeps your chats.** Every chat is saved and comes back after a restart, and a chat picks up where it left off with opencode.
- **A tidier chat list.** Chats sort into Pinned, Today, Yesterday and older days. Hover a chat and click **…** (or right-click) to rename it in place, pin it, copy it or delete it.
- **A mark for each model.** DeepSeek, Nemotron, Big Pickle and other model families each get their own small round mark in the list and next to replies.
- **See how full the chat is.** A ring in the title bar shows how much of the model's context the chat uses, warns when it's nearly full, and notes when the chat was compacted.
- **Screenshots of the Live glass.** Print Screen, Alt+Print Screen and Win+Shift+S now capture MacClone with its real Live glass: MacClone holds the key for a moment, shows itself to the capture, then passes the key on.
- **Control Center no longer takes MacClone down.** The parts that read Night Light, Battery Saver, Airplane mode, Bluetooth and music info now run guarded; one that keeps failing turns itself off (Settings > About can turn it back on), and the log names the exact function if anything still crashes.
- **Alt+Tab stays MacClone's.** The keyboard hook that keeps Windows' own Alt+Tab away now reinstalls itself if Windows drops it.
- **Wallpaper glass follows live wallpapers.** With Wallpaper Engine or Lively, the Wallpaper glass now blurs the picture they show, refreshed every minute.

## What's in it

| Module | Status | Notes |
|---|---|---|
| Dock | Done | Smaller dock with its own glass, magnification, pinned + running apps, Downloads folder stack, Trash, drag to reorder, background: none / GIF / built-in animated backgrounds |
| Hide Windows taskbar | Done | Hidden only while MacClone runs. Restored on quit, crash (watchdog), safe mode, `--restore-taskbar`, uninstall |
| Menu bar | Done | Logo menu, active app name and menu, Wi-Fi/Ethernet, battery, volume, Control Center, search, English date and clock (12/24 h follows the Windows locale) |
| Control Center | Done | Wi-Fi, Bluetooth, Network, Do Not Disturb, Dark mode, brightness, volume, music with album art |
| Music | Done, not yet run on real Windows | A popup under the menu bar's music icon and in the Dynamic Island: album art, audio bars, seek, play/pause/next/back; follows the app that plays |
| MacChat | Works with opencode | Help > MacChat. Needs `opencode.exe` installed; replies come from opencode. Chats are saved in `%APPDATA%\MacClone\chats`; rename, pin and delete them in the list |
| Calendar | Done | Opens from the clock |
| Launcher | Done | Alt+Space (or Ctrl+Space) search for apps, files, web and quick math, plus an apps grid with pages |
| Intro + preview | Done | First-run intro, live previews of every module |
| Settings app | Done | Sidebar, glass, animated preview per module |
| Hot Corners | Done | Apps grid, Control Center, Desktop, Lock, Notifications, All Windows, Screen Off |
| Fullscreen / games | Done | Dock and menu bar hide in games; optional hide for every fullscreen app |
| MacClone's own notifications | Done | Banners top right, list under the calendar |
| Notifications from other apps | Done, not yet run on real Windows | Discord, WhatsApp, browsers… shown as MacClone banners with the app's name and icon; clicking opens the app. See "Notifications from other apps" |
| Window animations (minimise/genie) | Experimental | Minimize and restore only (the open and maximize effects were removed in 2.2). Off by default, warning before turning on, turns off by itself in games and fullscreen. No code injection |
| Installer / uninstaller | Done | MacCloneSetup.exe, per user, no admin |
| Perf overlay + benchmark | Done | Settings > System, `--bench`, `--idle-test` |

## MacChat and opencode

`src/macchat_api.cpp` connects MacChat to [opencode](https://opencode.ai). For each message it runs
`opencode run --format json [--session <id>] [--model <model>] "<message>"` and turns opencode's
JSON events into MacChat's activity rows and answer. Stop ends the opencode process.

| Setting (environment variable) | Default |
|---|---|
| `MACCHAT_OPENCODE` | Found by itself (see below), or picked with model menu > Choose opencode… |
| `MACCHAT_PROJECT_DIR` | Your user folder |
| `MACCHAT_OPENCODE_ARGS` | Nothing; extra arguments for `opencode run`, such as `--agent build` |

MacChat looks for opencode on PATH (read fresh from the registry), then in `~\.opencode\bin`,
`~\.bun\bin`, Scoop shims, `%APPDATA%\npm` (and the real `opencode.exe` inside its
`node_modules`), WinGet links, Chocolatey, mise and opencode folders in Program Files and AppData.
Only console programs count. If none is found, the reply's error card lists where it looked.

## How MacChat's API works

MacChat only draws. Everything it needs from an AI goes through four functions in
`src/macchat_api.h`, and their bodies are in `src/macchat_api.cpp`:

| Function | What to do in it |
|---|---|
| `Configured()` | Return `true` once your API is set up. While it returns `false`, MacChat runs in Demo mode. |
| `Models()` | The models to offer in the model menu, each with its effort levels (for example `low`, `medium`, `high`, `max`). |
| `Reply(request, emit, stop)` | Called on a worker thread for each message. Send the request to your API and call `emit` for what comes back: `ThinkingDelta`, `TextDelta`, `ToolStart` / `ToolOutput` / `ToolEnd`, `FileEdit` (with a diff), `Todos`, then `Done` (with token counts) or `Error`. Return when the reply ends or `stop` turns true. |
| `Stop()` | Called when Stop is pressed; cancel the request if your API allows it. |

`request.history` holds the whole chat, `request.model` and `request.effort` what the user picked.
`src/macchat_demo.cpp` shows every event in use. Rebuild with `./build-mingw.sh` or push to GitHub.

## Notifications from other apps

Windows keeps each user's notifications in a database in their own profile
(`%LOCALAPPDATA%\Microsoft\Windows\Notifications\wpndatabase.db`). MacClone opens it **read-only**
with Windows' own SQLite (`winsqlite3.dll`), wakes when that folder changes (plus a 2-second
check), and shows only notifications that arrive after it started. No admin rights, nothing
injected into other apps, nothing written to that database.

- Settings > Notifications > "Show notifications from all apps" (on by default) shows whether it's working.
- "Hide Windows' own banners" (off by default) turns off the pop-up banner of each app that has
  notified, so each one shows once. The notifications still go to Windows' notification center.
  Windows' system alerts (battery, security) keep Windows' banners. The old per-app values are
  saved in `HKCU\Software\MacClone\WindowsBanners` and put back when MacClone quits, after a
  crash (watchdog), when the switch is turned off, and on uninstall.
- The official API for this (UserNotificationListener) only works for apps with package identity,
  which needs a signed MSIX with a certificate trusted machine-wide (admin) or Developer Mode, so
  it isn't used.

## Font

Inter (by Rasmus Andersson and the Inter Project Authors, SIL Open Font License 1.1,
`res/fonts/OFL.txt`) is embedded in MacClone.exe and loaded privately with DirectWrite; nothing is
installed into Windows. Settings > Appearance > Font switches to Segoe UI or any installed font.
Apple's SF Pro is not included: its license allows it only for Apple platforms. If you have a font
installed that you may use, pick it in that menu.

## Safety

- No Windows system files are changed. Everything MacClone writes is per user (HKCU, %APPDATA%\MacClone, %LOCALAPPDATA%\Programs\MacClone).
- `MacClone.exe` starts a small watchdog that runs the shell. If the shell crashes the watchdog restores the taskbar and restarts it. Three crashes in two minutes = safe mode: MacClone stays off and the taskbar stays visible.
- Emergency stop: **Ctrl+Alt+Shift+M** (always restores the taskbar).
- Start Menu > MacClone > "MacClone - Restore Taskbar" restores the taskbar even if something went wrong.

## Install / run / quit / uninstall

- Install: run `MacCloneSetup.exe` (Windows SmartScreen may warn because it isn't signed: More info > Run anyway). Installs to `%LOCALAPPDATA%\Programs\MacClone`.
- Quit: logo menu > Quit MacClone, or `MacClone.exe --quit`, or Ctrl+Alt+Shift+M.
- Uninstall: Settings > Apps > MacClone > Uninstall, or Start Menu > MacClone > Uninstall MacClone. It removes every file, the settings and logs, the Run key, the uninstall entry, HKCU\Software\MacClone, shortcuts and scheduled tasks, restores the taskbar, the Windows banner setting and any per-app banners MacClone turned off, then lists what it removed.

## Updates

- Feed: the newest release of `hamadddds1/MacClone` from the GitHub API (no sign-in; GitHub allows
  60 such requests an hour per address, and MacClone asks a few times a day).
- CI writes the manifest into the release notes as
  `<!-- macclone-update {"version":"…","file":"MacCloneSetup.exe","size":…,"sha256":"…"} -->`.
  A release without it falls back to GitHub's own checksum of the asset; if both exist they must agree.
- Only `https://github.com/hamadddds1/MacClone/releases/download/…` is accepted from the official
  feed. The download goes to `%LOCALAPPDATA%\MacClone\Updates`, is checked, checked again just
  before it runs, and runs as `MacCloneSetup.exe --update --quiet --launch`. The installer keeps
  your startup and desktop settings, closes MacClone, installs, and opens the new one, which shows
  how it went. If anything fails, the old MacClone opens again.
- Testing: `MACCLONE_UPDATE_FEED` (or `Feed=` under `[Update]` in the settings file) points at another
  feed: a URL or a local JSON file, either GitHub's release JSON or a plain
  `{"version","url","size","sha256","notes"}`. `MACCLONE_UPDATE_CHECK_NOW=1` checks 2 seconds after
  start, and `MACCLONE_UPDATE_SLOW=1` slows local copies so the progress shows.

## Command line

| Flag | What it does |
|---|---|
| (none) | Watchdog + shell |
| `--quit` | Stop MacClone and restore the taskbar |
| `--restore-taskbar` | Same, from the Start Menu shortcut |
| `--settings` | Open Settings |
| `--bench N [--soak]` | Benchmark for N seconds, writes a report (`--report file`) |
| `--idle-test` | Measures CPU and wake-ups with nothing happening |
| `--selftest [--report file]` | Clicks the dock with real mouse messages, checks the notification parser and the notification path, writes PASS/FAIL lines |
| `--layered` | Force the layered-window fallback (used under Wine) |
| `--snapshot dir` | Saves screenshots of every surface (testing) |
| `--uninstall [--quiet] [--report file]` | Uninstall |
| Setup: `--quiet --no-autostart --desktop --launch --report file` | Silent install options |
| Setup: `--shots dir` | Demo of the installer pages, installs nothing |

## Icon mapping (all original, drawn in code)

| Where | Feature | Icon |
|---|---|---|
| App / installer | MacClone | Blue-violet glass tile with a menu bar line and a small dock (`IconMacClone`, res/macclone.ico) |
| Installer | Setup | Glass tile with a box and a down arrow (res/setup.ico) |
| Start Menu | Restore Taskbar | Glass tile with a taskbar and a curved arrow (res/restore.ico) |
| Uninstaller | Remove | MacClone tile with a red minus badge |
| Dock | Apps grid | Violet tile with a 3x3 grid of white squares (`IconApps`) |
| Dock | Downloads | Folder with a down arrow (`IconDownloads`) |
| Dock | Trash | Bin, empty / full (`IconTrash`) |
| Menu bar | Logo menu | Our own logo mark (`GLogo`) |
| Menu bar | Wi-Fi / Ethernet | Arcs with bars / plug (`GWifi`, `GEthernet`) |
| Menu bar | Battery | Battery with level and bolt (`GBattery`) |
| Menu bar | Volume | Speaker with waves (`GVolume`) |
| Menu bar | Control Center | Two toggle pills (`GControlCenter`) |
| Menu bar / launcher | Search | Magnifier (`GSearch`) |
| Control Center | Bluetooth / Network | Rune / globe (`GBluetooth`, `GGlobe`) |
| Control Center | Do Not Disturb / Dark mode | Moon / sun (`GMoon`, `GSun`) |
| Control Center | Media | Play, pause, next, back (`GPlay`, `GPause`, `GNext`) |
| Control Center | Open the floating player | Small window with a corner tile (drawn in panels.cpp) |
| Music player / tile | No album art | Music note on a pink-violet gradient (`mediaui::DrawArt`) |
| Help menu / MacChat | MacChat | Four-pointed sparkle on a blue-violet orb (`GSpark` in chat.cpp) |
| MacChat | Thinking | Light bulb (`GBulb`) |
| MacChat | Command / read / create / edit | Terminal, page, page with plus, pencil (`GTerminal`, `GDoc`, `GPencil`) |
| MacChat | Search / web / other tool | Magnifier, globe, gear (`GSearch`, `GGlobe`, `GGear`) |
| MacChat | Plan | Bulleted list (`GList`) |
| MacChat | New chat / copy / send | Square with pencil, two pages, up arrow (`GCompose`, `GCopy`, `GArrowUp`) |
| Launcher | Files / web / math | Folder outline, globe, calculator (`GFolderLine`, `GGlobe`, `GCalc`) |
| Settings sidebar | Modules | 2x2 tiles (`GGrid`) |
| Settings sidebar | Appearance | Half-filled circle (`GAppearance`) |
| Settings sidebar | Dock | Bar with icons (`GDock`) |
| Settings sidebar | Menu Bar | Bar along the top (`GMenuBar`) |
| Settings sidebar | Launcher | Magnifier (`GSearch`) |
| Settings sidebar | Notifications | Bell (`GBell`) |
| Settings sidebar | Hot Corners | Screen with arrows into corners (`GCorners`) |
| Settings sidebar | Window animations | Window pouring into a bar (`GGenie`) |
| Settings sidebar | System | Gear (`GGear`) |
| Settings sidebar | About | Info "i" (`GInfo`) |
| Settings modules | Animated background | Sparkles (`GSparkles`) |
| Settings modules | Performance overlay | Gauge (`GGauge`) |
| Alerts | Safe mode / safety | Shield (`GShield`) |

## Build

- Linux or MSYS2: `./build-mingw.sh` (MinGW-w64). Windows: `build.bat` from an MSYS2 UCRT64 setup.
- Output: `build/MacClone.exe` and `build/MacCloneSetup.exe` (the same program with MacClone.exe embedded).
- GitHub Actions (`.github/workflows/build.yml`) builds both on every push and pull request on
  Ubuntu 24.04 with MinGW-w64 and uploads them as the run's artifact (with SHA-256 sums). When a push
  to `main` carries a new version (`MACCLONE_VERSION` in `src/common.h`), it also creates the tag
  `v<version>` and a GitHub release with only `MacCloneSetup.exe` attached, by itself. The notes come
  from this README's "What's new" section and end with the update manifest (see "Updates").

## Tests (run in Wine 9 on Linux, software rendering)

Wine has no DirectComposition, so these ran on the layered fallback: every frame is copied from the
GPU (here: llvmpipe, a CPU rasteriser) to the CPU and pushed with UpdateLayeredWindow. On Windows
MacClone uses DirectComposition flip swap chains and that copy doesn't happen, so "present" times
below are Wine-only, and the 2.1 frame clock and global blur (GPU path) are not exercised here.
Reports are in `tests/`.

- `--selftest` (2.4.0): 25 of 25 pass. Besides the earlier checks (toast parsing, dock clicks open
  the launcher and launch a pinned app, notifications, banners, app list and search, menus under
  their item, rounded icons), MacChat's demo reply holds thinking, 3 tools, an edit, a plan and an
  answer; a sent message gets its reply through the worker thread; the music player opens, is
  remembered, and play/pause shows the new state at once. Wine has no media sessions, so the real
  song reader was not exercised.
- `--snapshot`: 89 screenshots, including MacChat (empty, working, done, activity open, light) and
  the music player (dark and light). Corners zoomed 4x on a pink background: every panel, menu,
  alert, banner, the dock, MacChat and the player are rounded with no square edge.
- Idle 30 s (2.4.0): 0.000 s CPU, 1 wake-up, 0 frames drawn. MacChat and the music reader cost
  nothing until opened; the player polls the song once a second and draws only while music plays.
- Benchmark 40 s, MacClone's own drawing time per frame ("build"): dock magnify 1.25 ms, Control
  Center 0.73 ms, launcher grid 1.25 ms, Settings 4.11 ms, stress 5.82 ms (2.0: 1.17, 0.98, 2.63,
  3.26, 5.33). Wine's software present still dominates there (7 to 33 ms per frame).
- Install -> run -> uninstall (quiet): both ok, install folder removed.
- Wine has no winsqlite3.dll, so the notification reader reports "not available" there; the query
  was checked against a test database with the same tables.

Not tested on real Windows yet: reading the playing song, album art and the audio bars (Wine has
no media sessions or loopback audio, so the bars there show a made-up beat), the vblank frame clock and DirectComposition pacing, the cached
global blur, reading the real notification database, hiding Windows' banners taking effect, Inter
through DirectWrite on Windows, multiple monitors, Bluetooth and brightness.

To send frame times: Settings > System > Performance overlay on, use MacClone for a minute
(dock sweeps, launcher pages, drag Settings), then send `%APPDATA%\MacClone\logs\frametimes.csv`.
