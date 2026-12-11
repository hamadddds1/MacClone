// System status and switches for the menu bar and Control Center: wifi, battery, volume,
// brightness, dark mode, Do Not Disturb, media keys and power actions.
#pragma once
#include "common.h"

#include <atomic>
#include <mutex>

namespace sys {

struct Network {
    std::wstring ssid;
    std::wstring profile;   // saved profile name ("" if this network was never joined)
    int bars = 0;           // 0..3
    bool secured = false;
    bool connected = false;
};

struct Status {
    bool hasBattery = false;
    float battery = 1.0f;
    bool charging = false;
    bool wifiAdapter = false;
    bool wifiOn = false;
    bool wifiConnected = false;
    bool wifiConnecting = false; // joining a network right now
    int wifiBars = 0;
    std::wstring ssid;
    bool ethernet = false;
    float volume = 0.5f;
    bool muted = false;
    bool hasAudio = false;
    int bluetooth = -1;     // -1 no adapter, 0 off or unknown, 1 on
};

// Starts watching. notify receives WM_MC_STATUS when something changed and WM_MC_NETWORKS when
// a wifi scan finished.
void Start(HWND notify);
void Stop();
Status Get();
// Test hook: Get() returns this status instead of the real one (nullptr: back to the real one).
void SetTestStatus(const Status* s);
// Re-reads everything now (cheap).
void Refresh();
// Re-reads only the battery and power source (on Windows' power events). Returns true if changed.
bool RefreshPower();

void SetVolume(float v);
void SetMuted(bool m);

// Brightness of the built-in or external screen (0..1, -1 if it can't be read). Work happens on
// a background thread; the value returned is the last one read.
float Brightness();
void SetBrightness(float v);
bool BrightnessSupported();

bool AppsDark();
void SetDarkMode(bool dark);

// Windows' "Do not disturb" for notifications. Experimental: Windows has no public switch.
bool DoNotDisturb();
void SetDoNotDisturb(bool on);

void ScanWifi();
std::vector<Network> Networks();
// Joins a saved network. Returns false if it needs a password (open Windows wifi settings then).
bool Connect(const Network& n);
void Disconnect();
// Turns the wifi radio on or off. Returns false if Windows did not allow it.
bool SetWifiOn(bool on);

enum class MediaKey { PlayPause, Next, Prev };
void Media(MediaKey k);

void Sleep();
void Restart();
void ShutDown();
void Lock();
void LogOff();

// Opens a page of Windows Settings, for example L"ms-settings:bluetooth".
void OpenSettingsPage(const wchar_t* uri);

// Sound outputs (speakers, headphones, monitors, AirPods) and which one Windows plays to.
struct AudioOut {
    std::wstring id;
    std::wstring name;   // "Speakers (Realtek(R) Audio)"
    bool isDefault = false;
};
std::vector<AudioOut> AudioOutputs();
// Makes Windows play everything through this output. Returns false if Windows refused.
bool SetAudioOutput(const std::wstring& id);
void SetTestAudioOutputs(const std::vector<AudioOut>* outs); // self-test: a fake list (nullptr: real)

// Night Light. -1: this PC has none (or Windows keeps it where MacClone can't read it).
// Experimental: Windows has no public switch, so this flips the same setting the Settings app
// writes; if its layout is not the one MacClone knows, it opens Night Light settings instead.
int NightLight();
bool SetNightLight(bool on);
// The setting's data turned on or off in place. Returns false if its layout is unknown (the
// self-test uses this on sample data).
bool FlipNightLightData(std::vector<unsigned char>& data, bool on);

// Battery saver (energy saver on Windows 11). -1: no battery.
int BatterySaver();

// Airplane mode. -1: Windows' radio switch is not available here.
int AirplaneMode();
bool SetAirplaneMode(bool on);

// Night Light, battery saver and airplane mode as last read (-1 unknown or not available).
// Control Center shows these at once and asks for a fresh read with ReadQuick(), which runs on a
// worker thread, each reader inside crash::Guard (airplane mode uses an undocumented part of
// Windows), and posts WM_MC_STATUS when done.
struct Quick {
    int night = -1, saver = -1, airplane = -1;
    bool read = false; // read at least once
};
Quick QuickState();
void ReadQuick();
// Turns airplane mode on or off on the worker thread; the new state follows by WM_MC_STATUS.
void SetAirplaneModeAsync(bool on);

} // namespace sys
