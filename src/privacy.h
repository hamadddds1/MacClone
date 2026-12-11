// Camera and microphone in use: Windows writes, for every app that opens the camera or the
// microphone, when it started and when it stopped. A start with no stop means in use now.
// A background thread waits for Windows to change those entries (no polling) and posts
// WM_MC_PRIVACY when the list of apps in use changes.
#pragma once
#include "common.h"

#include <string>
#include <vector>

namespace privacy {

struct User {
    std::wstring app;      // a name people know ("Zoom", "Camera")
    bool camera = false, mic = false;
};

void Start(HWND notify);
void Stop();
std::vector<User> Users();          // apps using the camera or microphone now
bool CameraOn();
bool MicOn();

// Test hooks and pure helpers.
void SetTestUsers(const std::vector<User>* users); // nullptr: back to the real list
std::wstring FriendlyName(const std::wstring& key); // "C:#Program Files#Zoom#bin#Zoom.exe" -> "Zoom"
bool InUse(uint64_t started, uint64_t stopped);

} // namespace privacy
