#pragma once
// Dynamic wallpaper: a wallpaper that follows the time of day.
//  - Built-in sky: MacClone paints a sky with hills itself (dawn, day, sunset, night with stars),
//    a new picture about every 20 minutes. No files to download.
//  - Folder: the user's own pictures, sorted by name and spread over the day. The first starts at
//    06:00, so two pictures are a day and a night picture.
// Turning it off puts back the wallpaper that was there before.
#include <windows.h>

#include <atomic>
#include <ctime>
#include <string>
#include <thread>
#include <vector>

#include "common.h"

namespace wall {

enum Mode { kOff = 0, kSky = 1, kFolder = 2 };

// Minutes after midnight, local time.
int MinuteOfDay(time_t now);

// Sky colors at a minute of the day (blended between keyframes).
struct Colors {
    COLORREF top, horizon, farHill, nearHill, glow;
    float night;  // 0 day .. 1 full night (stars, moon)
};
Colors SkyAt(int minute);

// Paints the sky at a minute of the day, w x h, premultiplied BGRA with alpha 255.
IconPixels RenderSky(int w, int h, int minute);

// The user's pictures in a folder (jpg, jpeg, png, bmp), sorted by name, at most 96.
std::vector<std::wstring> FolderPictures(const std::wstring& dir);

// Which of `count` pictures shows at a minute of the day (the first from 06:00).
int PickIndex(int count, int minute);
// Seconds until the picture changes, for `count` pictures (the sky changes every 20 minutes).
int SecondsToNext(int count, int minute);
constexpr int kSkyStep = 20;  // minutes between sky pictures

// Saves BGRA pixels as a JPEG (quality 0.92).
bool SaveJpeg(const IconPixels& img, const std::wstring& path);

// Windows' wallpaper.
std::wstring Current();
bool Set(const std::wstring& path);

// Accent color from the wallpaper: the most common vivid color, made bright enough for buttons.
// Returns 0xRRGGBB, or -1 when the picture has no real color (gray, black, white).
int PickAccent(const uint8_t* bgra, int w, int h, int stride);
// Reads the desktop picture (or its plain color) and picks its accent. Slow: call off the UI thread.
int WallpaperAccent();

// Keeps the wallpaper up to date. Renders and sets it on a worker thread, so the UI never waits.
class Dynamic {
public:
    ~Dynamic();
    // Shows the right picture for now. `force` sets it even when the same picture is up.
    // False when a picture is still being made (try again shortly).
    bool Update(int mode, const std::wstring& folder, bool force = false);
    // Seconds until the next change (0 when off or nothing to show).
    int NextIn(int mode, const std::wstring& folder) const;
    void Reset() { lastKey_.clear(); }
    const std::wstring& LastPath() const { return lastPath_; }

private:
    void Join();
    std::thread worker_;
    std::atomic<bool> busy_{false};
    std::wstring lastKey_, lastPath_;
};

}  // namespace wall
