// Colors, text and MacClone's own vector icons. Every glyph and icon here is drawn from scratch;
// none of Apple's artwork or fonts is used.
#pragma once
#include "gfx.h"

namespace ui {

struct Theme {
    bool dark = true;
    D2D1_COLOR_F text, text2, text3, separator, hover, pressed, accent, onAccent, control, knob, field, danger;
};

const Theme& Th();
void SetDark(bool dark);
// Theme color (0 blue 1 purple 2 pink 3 red 4 orange 5 yellow 6 green 7 graphite).
void SetAccent(int accent);
// The accent picked from the wallpaper (0xRRGGBB, -1 none), used when the accent is 8.
void SetWallpaperAccent(int rgb);
D2D1_COLOR_F Accent(int i);

D2D1_COLOR_F Rgba(int r, int g, int b, float a = 1.0f);
D2D1_COLOR_F Alpha(D2D1_COLOR_F c, float a);
D2D1_RECT_F Inset(const D2D1_RECT_F& r, float dx, float dy);
bool Contains(const D2D1_RECT_F& r, float x, float y);

// Text ------------------------------------------------------------------------------------------
enum Align { kLeft = 0, kCenter = 1, kRight = 2 };
IDWriteTextFormat* Font(float px, DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL, bool display = false);
// The interface font: "Inter" (bundled, the default), "" for Windows' own (Segoe UI), or any
// installed family. A family that isn't installed falls back to Inter.
void SetFontFamily(const std::wstring& family);
// The family and collection text is drawn with now (for code that makes its own text formats).
const std::wstring& FontFamily();
IDWriteFontCollection* FontCollection();
// Installed font families, sorted (for the picker).
std::vector<std::wstring> SystemFontFamilies();
// True when the bundled Inter could be loaded.
bool InterAvailable();
void Text(ID2D1DeviceContext* dc, const std::wstring& s, const D2D1_RECT_F& r, float px, D2D1_COLOR_F color,
          int align = kLeft, DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL, bool wrap = false,
          bool display = false);
D2D1_SIZE_F Measure(const std::wstring& s, float px, DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL,
                    float maxW = 100000.0f, bool display = false);

// Shapes ----------------------------------------------------------------------------------------
void FillRR(ID2D1DeviceContext* dc, const D2D1_RECT_F& r, float radius, D2D1_COLOR_F c);
void StrokeRR(ID2D1DeviceContext* dc, const D2D1_RECT_F& r, float radius, D2D1_COLOR_F c, float width = 1.0f);
void FillCircle(ID2D1DeviceContext* dc, float cx, float cy, float radius, D2D1_COLOR_F c);
// Stroked arc (degrees, 0 = right, counter-clockwise) and a line, both with round ends.
void ArcStroke(ID2D1DeviceContext* dc, float cx, float cy, float r, float a0, float a1, D2D1_COLOR_F c, float w);
void Line(ID2D1DeviceContext* dc, D2D1_POINT_2F a, D2D1_POINT_2F b, D2D1_COLOR_F c, float w);
ComPtr<ID2D1Brush> Gradient(ID2D1DeviceContext* dc, D2D1_POINT_2F a, D2D1_POINT_2F b, D2D1_COLOR_F c0,
                                          D2D1_COLOR_F c1);

// Line glyphs, drawn in a square box in the given color -------------------------------------------
void GLogo(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c);
void GWifi(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c, int bars); // bars -1 = off
void GEthernet(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c);
void GBattery(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c, float level, bool charging);
void GVolume(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c, float level, bool muted);
void GControlCenter(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c);
void GBluetooth(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c);
void GMoon(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c);
void GSun(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c);
void GSearch(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c);
void GGear(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c);
void GPlay(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c);
void GPause(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c);
void GNext(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c, bool back);
void GChevron(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c, int dir); // 0 right 1 down 2 left 3 up
void GCheck(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c);
void GClose(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c);
void GPlusMinus(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c, bool plus);
void GDisplay(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c);
void GBell(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c);
void GShield(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c);
void GDock(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c);
void GMenuBar(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c);
void GPalette(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c);
void GInfo(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c);
void GWindows(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c); // stacked windows
void GPower(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c);
void GDownload(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c);
void GCalc(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c);
void GGlobe(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c);
void GFolderLine(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c);
void GAppearance(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c); // half-filled circle: light/dark
void GGrid(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c);       // 2x2 tiles: all modules
void GCorners(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c);    // screen with arrows into corners
void GGenie(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c);      // window pouring into a bar
void GGauge(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c);      // speedometer: performance
void GSparkles(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c);   // animated background
void GWifiLevel(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c, float level, float sweep, bool off);
void GHeadphones(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c);
void GEarbuds(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c);
void GSpeakerBox(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c);
void GKeyboard(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c);
void GMouse(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c);
void GGamepad(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c);
void GPhone(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c);
void GLaptop(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c);
void GAirplane(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c);
void GLeaf(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c);
// Stage Manager: one window in front, three small ones at its left.
void GStage(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c);
void GCamera(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c);
void GMic(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c);
void GMarkup(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c);
void GUndo(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c);
void GDeviceKind(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c, int kind); // bt::Kind

// Full-color icons -------------------------------------------------------------------------------
void IconApps(ID2D1DeviceContext* dc, const D2D1_RECT_F& r);
// A soft round glow (strongest at the center, fading to nothing at rx, ry), drawn as stacked
// ellipses so it looks the same with every Direct2D version.
void SoftGlow(ID2D1DeviceContext* dc, float cx, float cy, float rx, float ry, D2D1_COLOR_F c);
// Fills a rectangle whose top corners (or bottom corners) are rounded and the others square.
void FillHalfRounded(ID2D1DeviceContext* dc, const D2D1_RECT_F& r, float radius, ID2D1Brush* brush, bool roundTop);
// Stand-in for an app whose own icon has not loaded: a rounded plate with a window on it.
void IconGenericApp(ID2D1DeviceContext* dc, const D2D1_RECT_F& r);
void IconDownloads(ID2D1DeviceContext* dc, const D2D1_RECT_F& r);
void IconTrash(ID2D1DeviceContext* dc, const D2D1_RECT_F& r, bool full);
void IconSettings(ID2D1DeviceContext* dc, const D2D1_RECT_F& r);
void IconMacClone(ID2D1DeviceContext* dc, const D2D1_RECT_F& r);
// A rounded colored badge with a white glyph inside (Settings sidebar, Control Center tiles).
void Badge(ID2D1DeviceContext* dc, const D2D1_RECT_F& r, D2D1_COLOR_F top, D2D1_COLOR_F bottom,
           void (*glyph)(ID2D1DeviceContext*, const D2D1_RECT_F&, D2D1_COLOR_F));

} // namespace ui
