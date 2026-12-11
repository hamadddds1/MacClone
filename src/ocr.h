// Live Text: reads the text in a picture with Windows' own text recognition (Windows.Media.Ocr,
// the same engine the Snipping Tool's "Text actions" and PowerToys Text Extractor use). Nothing
// is sent anywhere; it runs on the PC. Windows needs a recognition language installed for one of
// the user's languages (most installs have one); without it, Read() says so.
#pragma once
#include "common.h"

namespace ocr {

// Who asked (Result::tag), so the answer goes back to the right place.
enum : int { kTagLiveText = 1, kTagQuickLook = 2 };

struct Result {
    bool ok = false;      // the engine ran (ok with empty text means "no text found")
    std::wstring text;    // the lines, top to bottom, one per line
    std::wstring error;   // why it couldn't run, in plain words
    int tag = 0;          // passed through from ReadAsync
};

// True when this PC can recognise text at all (checked once, cheaply).
bool Available();
// Snapshots: pretend text can be read (shows "Copy Text" in Quick Look).
void SetAvailableForTest(bool on);

// Reads the text in a picture (BGRA, top-down rows of w*4 bytes). Blocks for up to a few
// seconds: call it off the UI thread.
Result Read(const IconPixels& img);

// Reads on a worker thread, then posts `msg` to `notify` with a new Result* in lParam (the
// receiver deletes it).
void ReadAsync(IconPixels img, HWND notify, UINT msg, int tag);

// Pure helpers (self-test):
// How much to enlarge a picture before reading it. Small screen text reads far better at 2x, as
// long as the result stays under the engine's limit. 0 when it is too large to read at all.
int ScaleFor(int w, int h, int maxDim);
// Enlarges a picture by a whole factor, smoothly (bilinear).
IconPixels Enlarge(const IconPixels& img, int factor);
// Joins recognised lines with line breaks, dropping empty ones.
std::wstring JoinLines(const std::vector<std::wstring>& lines);

} // namespace ocr
