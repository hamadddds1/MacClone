// Bluetooth devices: the paired ones, which are connected, their battery, and connect/disconnect for
// headphones and speakers. All work runs on a background thread; the window gets WM_MC_BT when the
// list changed, and TakeChanges() says which devices just connected or disconnected.
#pragma once
#include "common.h"

#include <string>
#include <vector>

namespace bt {

enum class Kind { Headphones, Speaker, Keyboard, Mouse, Gamepad, Phone, Computer, Other };

struct Device {
    std::wstring name;
    unsigned long long addr = 0;
    Kind kind = Kind::Other;
    bool connected = false;
    bool audio = false;      // has a Windows sound device MacClone can connect or disconnect
    int battery = -1;        // 0..100, -1 if Windows doesn't know
    bool busy = false;       // connecting or disconnecting right now
};

struct Change {
    Device dev;
    bool connected = false;
};

// Starts watching (call once the window exists). Safe without a Bluetooth adapter.
void Start(HWND notify);
void Stop();
// Reads the devices again soon (after a device or sound change). Cheap to call often.
void Refresh();
std::vector<Device> Devices();
// The devices that connected or disconnected since the last call (not the first read after start).
std::vector<Change> TakeChanges();
// Connects or disconnects a headphone or speaker. Returns false when it can't be done from here
// (then the caller opens Windows' Bluetooth settings).
bool Toggle(const Device& d);
// The default sound output is a Bluetooth device (headphones in the menu bar instead of a speaker).
bool OutputIsBluetooth();
std::wstring OutputName();

// Test hooks: a fake device list, and a fake change, for the self-test and snapshots.
void SetTestDevices(const std::vector<Device>& devs);
void PushTestChange(const Change& c);

const wchar_t* KindName(Kind k);
// The kind from a Bluetooth class-of-device number.
Kind KindFromClass(unsigned long cod);

} // namespace bt
