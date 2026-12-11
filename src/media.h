// What is playing: the song, its album art and its controls, read from Windows' media sessions
// (the same list the volume flyout shows: Spotify, browsers, Media Player…). Also an audio
// visualizer that listens to the speakers' output.
//
// Nothing runs while nobody looks: the reader only polls while a window showing the song is open
// (Watch), and the visualizer only listens while one draws it (Listen).
#pragma once
#include "common.h"

#include <array>
#include <cstdint>

namespace media {

struct NowPlaying {
    bool has = false;          // a media session exists
    std::wstring title, artist, album, app;
    bool playing = false;
    bool canPrev = false, canNext = false, canSeek = false, canPlayPause = true;
    double position = 0;       // seconds at `positionAt`
    double positionAt = 0;     // mc::Now() when position was true
    double duration = 0;       // seconds, 0 when unknown
    uint64_t artGen = 0;       // changes when the album art changes
    double Position(double now) const {
        double p = position + (playing ? now - positionAt : 0);
        if (duration > 0 && p > duration) p = duration;
        return p < 0 ? 0 : p;
    }
};

// Album art as 32-bit premultiplied BGRA, square.
struct Art {
    int size = 0;
    std::vector<uint8_t> px;
    uint64_t gen = 0;
};

// The window that gets WM_MC_MEDIA when anything changes.
void SetNotifyWindow(HWND hwnd);
// Watchers: while one or more exist the reader polls once a second.
void Watch(bool on);
// The menu bar's music icon: while on, look every 3 seconds (only when nobody watches closer).
void Background(bool on);
// Someone is looking right now (a panel drawing the song): poll for the next few seconds.
void Touch();
// Ask for a fresh read now (for example as a panel opens).
void Refresh();
NowPlaying Current();
Art CurrentArt();
// True once a reader for Windows' media sessions is available on this PC.
bool Available();

// Every app that tells Windows what it plays, one line per app. MacClone controls one of them:
// the one picked by hand, or (automatic) the one actually playing, so a paused browser tab never
// steals the controls from Spotify.
struct Source {
    std::wstring app;
    bool playing = false;
};
std::vector<Source> Sources();
std::wstring Chosen();                 // the app picked by hand; empty means automatic
void Choose(const std::wstring& app);  // empty: automatic
// Which of the sessions to control: the chosen app when it has one, else Windows' current one if
// it plays, else the first that plays, else Windows' current one. -1 when there are none.
int PickSession(const std::vector<Source>& list, int current, const std::wstring& chosen);
// Tests: a fixed list of sources (with SetTestSong on).
void SetTestSources(const std::vector<Source>& list);

enum class Command { PlayPause, Next, Prev };
void Send(Command c);
void Seek(double seconds);

// The visualizer: bands from low to high, each 0..1, smoothed. Listen(true) starts listening to
// the speakers' output (Windows "loopback"); with no audio device it reports silence.
constexpr int kBands = 24;
void Listen(bool on);
std::array<float, kBands> Levels();
bool Hearing(); // a loopback capture is running

// Tests: a fixed song so screenshots show the player without anything playing.
void SetTestSong(bool on);

} // namespace media
