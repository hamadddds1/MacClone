# MacClone changelog

Older release notes. The newest ones are at the top of the [README](README.md).

## What's new in 0.0.0.6

- **Dynamic Island.** A music pill at the top of the screen, the player on hover, and news when headphones connect, the charger plugs in or Focus changes.
- **Bluetooth in Control Center.** Connect and disconnect headphones in a tap, with an animated card when they join.
- **A simpler music player.** A small popup under the menu bar's music icon replaces the floating player. It follows the app that plays, and Ctrl+Alt+Space plays or pauses anywhere.
- **A livelier menu bar.** Status icons animate, and it can show CPU, memory and network speed, a camera and microphone dot, other apps' tray icons, and your calendar events.
- **Spotlight, Mission Control and a Mac-style Alt+Tab.** Find files, settings and unit conversions, see every window at once, and switch with big app icons.
- **Quick Look, Stage Manager, desktop widgets and window tiling.**
- **Better screenshots.** A thumbnail slides in after each one, with a pencil to blur parts; Win+Alt+S takes scrolling screenshots and Win+Shift+C copies any color.
- **Clipboard history and Live Text.** Win+Alt+V shows what you copied; Win+Shift+T copies text from anywhere on screen.
- **Focus modes and grouped notifications.** Do Not Disturb, Work, Personal and Sleep; notifications stack per app; the dock shows badges.
- **Dynamic wallpaper and an accent color from your wallpaper.**
- **Steadier and lighter.** A second monitor works, settings survive a crash, MacClone pauses while the PC is locked, and closed windows give their memory back.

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
