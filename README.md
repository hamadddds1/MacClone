# MacClone 0.0.0.5

A macOS-inspired desktop shell for Windows 10/11, written in C++ (Direct2D + DirectComposition).
It replaces the Windows taskbar while it runs and gives it back when it stops.

"Mac" and "macOS" are trademarks of Apple Inc. MacClone is an independent project, not made by or
affiliated with Apple. It uses no Apple icons, fonts, wallpapers or sounds: every icon and glyph is
drawn in code (src/ui.cpp, src/dock.cpp, res/macclone.ico from tools/make_icons.py).

## What's new in 0.0.0.5

- **MacClone updates itself.** It looks for a new release 30 seconds after it starts and then every
  6 hours (Settings > About > Software Update, on by default), or now from the logo menu >
  **Check for Updates…**. A card slides in at the top right with what's new; **Update Now** downloads
  the installer, checks its size and SHA-256, installs it and restarts MacClone, each step animated.
  It waits while a full-screen app or game runs, and **Skip This Version** stops asking for that one.
- **Releases carry only MacCloneSetup.exe.** The checksum lives in the release notes as a small
  hidden JSON manifest that the updater reads, so there's no separate MacClone.exe or SHA256SUMS.txt.
  GitHub still adds its own "Source code" downloads to every release.
- Settings > About shows the real version.

## What's new in 0.0.0.4

- **MacChat finds opencode wherever it is installed**: on PATH (read fresh, so a new install is
  found without restarting MacClone), the install script's `~\.opencode\bin`, npm (the real
  program inside `node_modules`, or the `opencode.cmd` shim), Bun, Scoop, WinGet, Chocolatey, mise,
  and the desktop app's command-line program. The desktop app's window program is never started by
  mistake. You can also pick it yourself: model menu > **Choose opencode…**.
- **MacChat shows why opencode failed**: opencode's own error message, not just "no reply".
  Stop now also ends anything opencode started, and opencode runs in your user folder.
- **Copy works on failed replies too**: it copies the error when there is no answer, says
  "Nothing copied" when there is nothing, and retries when another app holds the clipboard.
- **Screenshots show MacClone again.** Print Screen (with or without Alt or Win) and Win+Shift+S make
  MacClone visible to captures for 10 seconds, while the Live glass holds its picture still so it
  never blurs itself. For screen recorders, Settings > Glass > **Show in screen recordings** makes
  Live glass blur the wallpaper and keeps MacClone always visible.

## What's new in 0.0.0.3

- **MacChat talks to opencode.** `src/macchat_api.cpp` runs `opencode run --format json` in the
  project folder and shows its thinking, tool calls (commands, reads, searches, edits) and answer
  as they stream in. Each chat keeps its own opencode session. Models: DeepSeek Flash, Nemotron
  Lightning and Big Pickle (opencode's free models). See "MacChat and opencode" below.

## What's new in 0.0.0.2 (was 2.4)

- **MacChat** (Help > MacChat): a Mac-style chat window for an AI of your choice. It shows the
  reply as it happens: thinking, commands with their output, files read, searches, file edits with
  their diff, and the to-do plan, each as a row that opens and folds, then the answer streaming in
  with light formatting. A finished reply folds its activity into one "Show all activity" line.
  Pick the model and the effort (Low, Medium, High, Max), keep several chats, stop a reply, copy
  an answer. MacChat has no AI built in: see "Connecting MacChat to your API" below. Until then it
  runs in Demo mode with a recorded reply.
- **No square corners anywhere.** Every window is now clipped to its rounded panel plus its
  shadow, and the shadow fades to nothing before that edge, so no dark square shows around menus,
  panels, alerts, banners, the launcher, Settings or the dock. Clicks on a shadow pass through to
  the window below.
- **Music with album art.** The Control Center's music tile shows the song Windows reports as
  playing (Spotify, browsers, Media Player…), with its album art, artist and controls.
- **Floating music player**, opened from the button on that tile: album art with rings that ripple
  out to the beat, bars that follow what the speakers play, a progress bar you can drag to seek,
  and play, pause, next and back. It stays on top, can be dragged anywhere, and remembers its spot.
  It only reads the song and listens to the sound while it is open.

## What's new in 2.3

- **App list works like the Start menu.** The launcher reads the same list Windows' Start menu
  uses (installed desktop and Store apps, Chrome included) and leaves out uninstallers, help files,
  web links, SDK tools and folders. Search ignores case, matches word starts and initials, and
  forgives one typo ("chorme" finds Chrome).
- **Menus open right under their menu bar item**, with no gap, and grow out of the item they belong to.
- **Dock icons are Windows' own icons**, loaded at high resolution, with retries if Windows is slow
  at start-up. Downloads and Trash use Windows' icons too. A missing icon now shows a neutral app
  icon instead of an empty grey tile.
- **Rounded everywhere.** Square app icons get rounded corners, and the square frame around the
  full-screen launcher is gone.
- **Dark installer and uninstaller**, with switches, gradient buttons and a progress bar, plus a new
  dark MacClone icon for the app, setup and restore tool.
- **Smoother animations** for launcher hover and press, menu open and close, and installer buttons.

## What's new in 2.2

- **No coloured frame or dim sheet around menus and popups.** Every MacClone window now turns off
  Windows' own frame: accent border (DWMWA_BORDER_COLOR = none), rounded corners, system
  backdrop, non-client rendering, and it re-applies that when the window becomes active. Each
  glass shadow is also kept inside its window, so it can never be cut off into a hard-edged dim
  rectangle. The bright rim on dark glass (banners) is softer.
- **No black flash when clicking a dock icon.** The dark "pressed" tint on the icon is gone.
- **Opening/maximize window effects removed.** They drew a copy of the window over the real one
  and looked broken. Minimize and restore (genie or scale) stay, still experimental and off by
  default.
- **Toggles slide.** The knob rides a spring (about 20 frames at 60 Hz, no first-frame jump) and
  the colour follows it. A change is applied 0.26 s later, after the knob has finished, because
  applying rebuilds the theme and other windows. The Control Center buttons, the Settings
  sidebar highlight and the launcher pages use the same spring.
- **Panels open smoothly.** Control Center, calendar, menus, launcher, Settings and alerts fade
  and scale on a GPU spring (DirectComposition). The animation now starts on the window's first
  presented frame instead of before the window had any content.
- **Notification banners slide on the GPU.** Each banner is its own small window, drawn once;
  the compositor slides it in from the right on a spring, glides the stack when one leaves, and
  slides it out. Nothing is redrawn per frame.
- **Battery is live.** The menu bar's battery percentage and charger state follow Windows'
  power events (GUID_BATTERY_PERCENTAGE_REMAINING, GUID_ACDC_POWER_SOURCE, PBT_APMPOWERSTATUSCHANGE),
  with no polling. The Battery menu updates while it's open.
- `--selftest` also checks the toggle spring, the banner stack (three shown, newest on top, they
  leave by themselves) and that the battery events are registered.

## What's new in 2.1

- **Dock clicks open apps again.** Releasing the mouse called ReleaseCapture, which sends
  WM_CAPTURECHANGED straight away; that handler cleared the pressed item before the click was
  checked, so no click (and no drag-to-reorder) ever finished. Covered by `--selftest`.
- **Smoother animation.** One frame clock waits for the screen's vertical blank (DXGI
  WaitForVBlank) and wakes the drawing loop once per refresh; animations are timed from
  DirectComposition's next-frame time instead of the moment the loop woke up. If vblank isn't
  usable it falls back to a high-resolution timer. When nothing moves the clock sleeps (0% CPU).
- **Glass no longer re-blurs while things move.** The screen is blurred once (quarter size, cached
  per look) and every glass panel just shows its part of that picture. A blur is redone only when
  what's behind changes. Settings is dragged by MacClone itself (no Windows move loop), so the
  glass follows the window in the same frame.
- **Frame-time log.** Turn on Settings > System > Performance overlay; it shows frame pacing
  (average/max interval, late frames, refresh rate, clock) and writes one line per second to
  `%APPDATA%\MacClone\logs\frametimes.csv`.
- **Notifications from every app** (Discord, WhatsApp, browsers, mail…), see below.
- **Font:** Inter is built in and is the default; Settings > Appearance > Font picks Segoe UI or
  any installed font.

## What's in it

| Module | Status | Notes |
|---|---|---|
| Dock | Done | Smaller dock with its own glass, magnification, pinned + running apps, Downloads folder stack, Trash, drag to reorder, background: none / GIF / built-in animated backgrounds |
| Hide Windows taskbar | Done | Hidden only while MacClone runs. Restored on quit, crash (watchdog), safe mode, `--restore-taskbar`, uninstall |
| Menu bar | Done | Logo menu, active app name and menu, Wi-Fi/Ethernet, battery, volume, Control Center, search, English date and clock (12/24 h follows the Windows locale) |
| Control Center | Done | Wi-Fi, Bluetooth, Network, Do Not Disturb, Dark mode, brightness, volume, music with album art |
| Floating music player | Done, not yet run on real Windows | Album art, ripple rings, audio bars, seek, play/pause/next/back; reads Windows' media sessions |
| MacChat | Works with opencode | Help > MacChat. Needs `opencode.exe` installed; replies come from opencode |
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
