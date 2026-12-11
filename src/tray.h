// Other apps' tray icons (the ones Windows shows by the clock), for the menu bar.
//
// Windows has no public way to read them, so MacClone does what other taskbar replacements do:
// it makes a hidden window with the taskbar's class name, puts it above Explorer's, and asks every
// app to add its icons again. Apps then send their icons to MacClone, which keeps a copy and passes
// every message straight on to Explorer, so Explorer's own tray stays complete. When MacClone stops,
// apps keep talking to Explorer as before.
//
// Off by default (Settings > Menu Bar > Other apps' icons); it runs on its own thread, so a slow
// Explorer never stalls MacClone's windows.
#pragma once
#include "common.h"

#include <cstdint>

namespace tray {

struct Item {
    std::wstring key;      // stable across restarts: exe name + the icon's id or GUID
    std::wstring exe;      // file name, lower case ("discord.exe")
    std::wstring tip;      // the tooltip, first line
    HWND hwnd = nullptr;   // the app's window that gets the clicks
    UINT id = 0;
    UINT callback = 0;     // the message the app wants for mouse events (0: none)
    UINT version = 0;      // NOTIFYICON_VERSION(_4)
    DWORD pid = 0;
    IconPixels icon;
    uint64_t gen = 0;      // changes when the icon changes
};

// Starts the stand-in tray (notify gets WM_MC_TRAY on any change). Safe to call again.
void Start(HWND notify);
void Stop();
bool Running();
// A copy of the icons, in the order they were added. Icons the app hid are left out.
std::vector<Item> Items();
// Puts the stand-in back above Explorer's tray if Explorer raised its own (cheap; call on events).
void KeepOnTop();
// True for a short while after MacClone itself asked apps to re-add their icons, so the app's
// "Explorer restarted" handler can ignore its own broadcast.
bool OwnBroadcast();
// Explorer restarted: ask apps to send their icons to the stand-in again, after a moment.
void ExplorerRestarted();

enum class Mouse { Left, Right, Double };
// Sends a click to the icon's app, as Explorer would. at = screen point under the icon.
void Click(const Item& item, Mouse m, POINT at);

// --- for the self-test ---------------------------------------------------------------------------
// One Shell_NotifyIcon message as Windows packs it (WM_COPYDATA with dwData 1).
struct Parsed {
    DWORD message = 0;     // NIM_ADD...
    UINT flags = 0, id = 0, callback = 0, version = 0;
    DWORD hwnd = 0, icon = 0, state = 0, stateMask = 0;
    GUID guid = {};
    std::wstring tip;
};
bool Parse(const void* data, size_t size, Parsed& out);
// Packs a message the way Windows does (for tests).
std::vector<uint8_t> Pack(DWORD message, DWORD hwnd, UINT id, UINT flags, UINT callback, const std::wstring& tip, DWORD state = 0,
                          DWORD stateMask = 0, UINT version = 0);
// Feeds a packed message to the list as if an app sent it (no forwarding).
void FeedForTest(const std::vector<uint8_t>& data);
void ClearForTest();

} // namespace tray
