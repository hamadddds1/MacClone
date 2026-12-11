#include "media.h"
#include "crash.h"

#include "sysinfo.h"

#include <audioclient.h>
#include <mmdeviceapi.h>
#include <wincodec.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <complex>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

// Windows' media sessions are a WinRT API (Windows.Media.Control). MinGW has no headers for it, so
// the few interfaces used here are called through their vtables, in the order Windows declares
// them, and the WinRT functions are loaded from combase.dll at run time. On a PC without them
// (old Windows, Wine) the reader simply reports nothing playing.

namespace media {
namespace {

using HSTR = void*;

struct WinRT {
    HMODULE combase = nullptr, shcore = nullptr;
    HRESULT(WINAPI* RoInitialize)(int) = nullptr;
    HRESULT(WINAPI* RoGetActivationFactory)(HSTR, REFIID, void**) = nullptr;
    HRESULT(WINAPI* CreateString)(const wchar_t*, UINT32, HSTR*) = nullptr;
    HRESULT(WINAPI* DeleteString)(HSTR) = nullptr;
    const wchar_t*(WINAPI* RawBuffer)(HSTR, UINT32*) = nullptr;
    HRESULT(WINAPI* StreamOverRAS)(IUnknown*, REFIID, void**) = nullptr;
    bool Load() {
        if (RoGetActivationFactory) return true;
        combase = LoadLibraryW(L"combase.dll");
        if (!combase) return false;
        RoInitialize = reinterpret_cast<decltype(RoInitialize)>(reinterpret_cast<void*>(GetProcAddress(combase, "RoInitialize")));
        RoGetActivationFactory =
            reinterpret_cast<decltype(RoGetActivationFactory)>(reinterpret_cast<void*>(GetProcAddress(combase, "RoGetActivationFactory")));
        CreateString = reinterpret_cast<decltype(CreateString)>(reinterpret_cast<void*>(GetProcAddress(combase, "WindowsCreateString")));
        DeleteString = reinterpret_cast<decltype(DeleteString)>(reinterpret_cast<void*>(GetProcAddress(combase, "WindowsDeleteString")));
        RawBuffer = reinterpret_cast<decltype(RawBuffer)>(reinterpret_cast<void*>(GetProcAddress(combase, "WindowsGetStringRawBuffer")));
        shcore = LoadLibraryW(L"shcore.dll");
        if (shcore)
            StreamOverRAS = reinterpret_cast<decltype(StreamOverRAS)>(
                reinterpret_cast<void*>(GetProcAddress(shcore, "CreateStreamOverRandomAccessStream")));
        if (!RoInitialize || !RoGetActivationFactory || !CreateString || !DeleteString || !RawBuffer) {
            RoGetActivationFactory = nullptr;
            return false;
        }
        return true;
    }
} g_rt;

// Calls vtable slot `slot` of a COM/WinRT object.
template <typename R, typename... A> R Call(void* obj, int slot, A... a) {
    using F = R(STDMETHODCALLTYPE*)(void*, A...);
    return (*reinterpret_cast<F**>(obj))[slot](obj, a...);
}
void Release(void*& p) {
    if (p) Call<ULONG>(p, 2);
    p = nullptr;
}
// An owning pointer to a WinRT object.
struct Obj {
    void* p = nullptr;
    Obj() = default;
    explicit Obj(void* q) : p(q) {}
    Obj(const Obj&) = delete;
    Obj& operator=(const Obj&) = delete;
    Obj(Obj&& o) noexcept : p(o.p) { o.p = nullptr; }
    Obj& operator=(Obj&& o) noexcept {
        if (this != &o) {
            Release(p);
            p = o.p;
            o.p = nullptr;
        }
        return *this;
    }
    ~Obj() { Release(p); }
    explicit operator bool() const { return p != nullptr; }
    void** Out() {
        Release(p);
        return &p;
    }
};

std::wstring Str(void* obj, int slot) {
    HSTR h = nullptr;
    if (!obj || FAILED(Call<HRESULT>(obj, slot, &h)) || !h) return L"";
    UINT32 n = 0;
    const wchar_t* s = g_rt.RawBuffer(h, &n);
    std::wstring r = s ? std::wstring(s, n) : L"";
    g_rt.DeleteString(h);
    return r;
}

// KSDATAFORMAT_SUBTYPE_IEEE_FLOAT, written out (MinGW's ksuser library isn't linked).
const GUID kSubtypeFloat = {0x00000003, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
const IID kIAsyncInfo = {0x00000036, 0x0000, 0x0000, {0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
const IID kManagerStatics = {0x2050c4ee, 0x11a0, 0x57de, {0xae, 0xd7, 0xc9, 0x7c, 0x70, 0x33, 0x82, 0x45}};

// Waits for a WinRT async operation (IAsyncOperation<T> or IAsyncAction) to finish.
bool Await(void* op, int timeoutMs = 4000) {
    if (!op) return false;
    Obj info;
    if (FAILED(Call<HRESULT>(op, 0, &kIAsyncInfo, info.Out())) || !info) return false;
    const double end = mc::Now() + timeoutMs / 1000.0;
    for (;;) {
        int status = 0;
        if (FAILED(Call<HRESULT>(info.p, 7, &status))) return false;
        if (status == 1) return true;        // Completed
        if (status != 0) return false;       // Canceled or Error
        if (mc::Now() > end) {
            Call<HRESULT>(info.p, 9);        // Cancel
            return false;
        }
        Sleep(4);
    }
}
// Runs an async operation that gives back an object, and returns it.
Obj AwaitObj(Obj op) {
    Obj r;
    if (op && Await(op.p)) Call<HRESULT>(op.p, 8, r.Out());
    return r;
}

// ---- State shared with the UI ------------------------------------------------------------------

std::mutex g_m;
std::condition_variable g_cv;
NowPlaying g_now;
Art g_art;
HWND g_notify = nullptr;
int g_watchers = 0;
double g_touchUntil = 0;
bool g_background = false; // the menu bar shows a music icon: look every 3 seconds
bool g_refresh = false;
std::deque<std::pair<Command, double>> g_cmds; // second: seek target (seconds) for Seek
const Command kSeek = static_cast<Command>(99);
bool g_readerStarted = false;
std::atomic<bool> g_available{false};
bool g_test = false;
std::vector<Source> g_sources;
std::wstring g_chosen;

void Post() {
    if (g_notify) PostMessageW(g_notify, WM_MC_MEDIA, 0, 0);
}

// Decodes album art (any format WIC reads) into a square premultiplied BGRA picture.
bool DecodeArt(IStream* stream, Art& out) {
    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))) return false;
    ComPtr<IWICBitmapDecoder> dec;
    if (FAILED(wic->CreateDecoderFromStream(stream, nullptr, WICDecodeMetadataCacheOnDemand, &dec))) return false;
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(dec->GetFrame(0, &frame))) return false;
    UINT w = 0, h = 0;
    frame->GetSize(&w, &h);
    if (!w || !h) return false;
    // Square crop from the middle (YouTube thumbnails are 16:9 with the art in the middle).
    const UINT side = std::min(w, h);
    WICRect crop = {static_cast<INT>((w - side) / 2), static_cast<INT>((h - side) / 2), static_cast<INT>(side), static_cast<INT>(side)};
    ComPtr<IWICBitmapClipper> clip;
    if (FAILED(wic->CreateBitmapClipper(&clip)) || FAILED(clip->Initialize(frame.Get(), &crop))) return false;
    const UINT size = std::min<UINT>(side, 320);
    ComPtr<IWICBitmapScaler> scaler;
    if (FAILED(wic->CreateBitmapScaler(&scaler)) || FAILED(scaler->Initialize(clip.Get(), size, size, WICBitmapInterpolationModeFant)))
        return false;
    ComPtr<IWICFormatConverter> conv;
    if (FAILED(wic->CreateFormatConverter(&conv)) ||
        FAILED(conv->Initialize(scaler.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)))
        return false;
    out.size = static_cast<int>(size);
    out.px.assign(static_cast<size_t>(size) * size * 4, 0);
    return SUCCEEDED(conv->CopyPixels(nullptr, size * 4, static_cast<UINT>(out.px.size()), out.px.data()));
}

// A made-up cover for the test song: a soft gradient with circles, so screenshots have art.
void TestArt(Art& a) {
    a.size = 256;
    a.px.assign(256 * 256 * 4, 255);
    for (int y = 0; y < 256; ++y)
        for (int x = 0; x < 256; ++x) {
            const float u = x / 255.0f, v = y / 255.0f;
            float r = 255 * (0.95f - 0.5f * v), g = 255 * (0.35f + 0.25f * u), b = 255 * (0.55f + 0.4f * v);
            const float d1 = std::hypot(u - 0.68f, v - 0.36f), d2 = std::hypot(u - 0.3f, v - 0.72f);
            if (d1 < 0.22f) { r = r * 0.4f + 255 * 0.6f; g = g * 0.4f + 210 * 0.6f; b = b * 0.4f + 120 * 0.6f; }
            if (d2 < 0.3f && d2 > 0.27f) { r = 255; g = 255; b = 255; }
            uint8_t* p = &a.px[(static_cast<size_t>(y) * 256 + x) * 4];
            p[0] = static_cast<uint8_t>(std::min(255.0f, b));
            p[1] = static_cast<uint8_t>(std::min(255.0f, g));
            p[2] = static_cast<uint8_t>(std::min(255.0f, r));
            p[3] = 255;
        }
}

// ---- The reader thread -------------------------------------------------------------------------

class Reader {
public:
    void Run() {
        if (!g_rt.Load()) return;
        g_rt.RoInitialize(1); // multithreaded
        HSTR cls = nullptr;
        const wchar_t* name = L"Windows.Media.Control.GlobalSystemMediaTransportControlsSessionManager";
        g_rt.CreateString(name, static_cast<UINT32>(wcslen(name)), &cls);
        Obj statics;
        const HRESULT hr = g_rt.RoGetActivationFactory(cls, kManagerStatics, statics.Out());
        g_rt.DeleteString(cls);
        if (FAILED(hr) || !statics) return;
        Obj op;
        if (FAILED(Call<HRESULT>(statics.p, 6, op.Out()))) return; // RequestAsync
        manager_ = AwaitObj(std::move(op));
        if (!manager_) return;
        g_available = true;
        for (;;) {
            std::vector<std::pair<Command, double>> cmds;
            {
                std::unique_lock<std::mutex> lock(g_m);
                // Poll once a second while someone watches; otherwise sleep until asked.
                auto ready = [] { return g_refresh || !g_cmds.empty(); };
                if (g_watchers > 0 || mc::Now() < g_touchUntil) g_cv.wait_for(lock, std::chrono::milliseconds(1000), ready);
                else if (g_background) g_cv.wait_for(lock, std::chrono::milliseconds(3000), ready);
                else g_cv.wait(lock, ready);
                g_refresh = false;
                cmds.assign(g_cmds.begin(), g_cmds.end());
                g_cmds.clear();
            }
            Obj session = Pick();
            for (const auto& c : cmds) Do(session.p, c.first, c.second);
            if (!cmds.empty()) Sleep(120); // let the player act before reading it back
            Read(session.p);
        }
    }

private:
    static bool IsPlaying(void* session) {
        Obj info;
        int status = 0;
        if (session && SUCCEEDED(Call<HRESULT>(session, 9, info.Out())) && info) Call<HRESULT>(info.p, 7, &status);
        return status == 4;
    }

    // Lists every session, publishes one line per app, and returns the one to control.
    Obj Pick() {
        Obj cur;
        Call<HRESULT>(manager_.p, 6, cur.Out()); // GetCurrentSession
        std::vector<Obj> objs;
        std::vector<Source> all;
        Obj list;
        if (SUCCEEDED(Call<HRESULT>(manager_.p, 7, list.Out())) && list) { // GetSessions
            UINT32 n = 0;
            Call<HRESULT>(list.p, 7, &n);
            for (UINT32 i = 0; i < n && i < 16; ++i) {
                Obj s;
                if (FAILED(Call<HRESULT>(list.p, 6, i, s.Out())) || !s) continue;
                all.push_back({Str(s.p, 6), IsPlaying(s.p)});
                objs.push_back(std::move(s));
            }
        }
        int current = -1;
        if (cur) {
            const std::wstring id = Str(cur.p, 6);
            for (size_t i = 0; i < all.size() && current < 0; ++i)
                if (all[i].app == id) current = static_cast<int>(i);
        }
        // One line per app for the picker.
        std::vector<Source> apps;
        for (const auto& a : all) {
            auto it = std::find_if(apps.begin(), apps.end(), [&](const Source& x) { return x.app == a.app; });
            if (it == apps.end()) apps.push_back(a);
            else it->playing = it->playing || a.playing;
        }
        std::wstring chosen;
        bool changed = false;
        {
            std::lock_guard<std::mutex> lock(g_m);
            if (g_test) return Obj();
            chosen = g_chosen;
            changed = apps.size() != g_sources.size();
            for (size_t i = 0; !changed && i < apps.size(); ++i)
                changed = apps[i].app != g_sources[i].app || apps[i].playing != g_sources[i].playing;
            if (changed) g_sources = apps;
        }
        if (changed) Post();
        if (all.empty()) return cur; // no list (older Windows): Windows' current session
        const int pick = PickSession(all, current, chosen);
        if (pick < 0) return Obj();
        return std::move(objs[static_cast<size_t>(pick)]);
    }

    void Do(void* session, Command c, double seek) {
        if (!session) {
            // No session to talk to: media keys still reach most players.
            if (c == Command::PlayPause) sys::Media(sys::MediaKey::PlayPause);
            if (c == Command::Next) sys::Media(sys::MediaKey::Next);
            if (c == Command::Prev) sys::Media(sys::MediaKey::Prev);
            return;
        }
        Obj op;
        if (c == Command::PlayPause) Call<HRESULT>(session, 20, op.Out());
        else if (c == Command::Next) Call<HRESULT>(session, 16, op.Out());
        else if (c == Command::Prev) Call<HRESULT>(session, 17, op.Out());
        else if (c == kSeek) Call<HRESULT>(session, 24, static_cast<INT64>(seek * 1e7), op.Out());
        if (op) Await(op.p, 1500);
    }

    void Read(void* session) {
        NowPlaying n;
        std::wstring key;
        Obj thumb;
        if (session) {
            n.has = true;
            n.app = Str(session, 6);
            Obj op;
            Call<HRESULT>(session, 7, op.Out()); // TryGetMediaPropertiesAsync
            Obj props = AwaitObj(std::move(op));
            if (props) {
                n.title = Str(props.p, 6);
                n.artist = Str(props.p, 9);
                if (n.artist.empty()) n.artist = Str(props.p, 8); // album artist
                n.album = Str(props.p, 10);
                Call<HRESULT>(props.p, 15, thumb.Out());
            }
            Obj info;
            if (SUCCEEDED(Call<HRESULT>(session, 9, info.Out())) && info) {
                int status = 0;
                Call<HRESULT>(info.p, 7, &status);
                n.playing = status == 4;
                Obj ctl;
                if (SUCCEEDED(Call<HRESULT>(info.p, 6, ctl.Out())) && ctl) {
                    boolean b = 0;
                    if (SUCCEEDED(Call<HRESULT>(ctl.p, 12, &b))) n.canNext = b;
                    if (SUCCEEDED(Call<HRESULT>(ctl.p, 13, &b))) n.canPrev = b;
                    if (SUCCEEDED(Call<HRESULT>(ctl.p, 16, &b))) n.canPlayPause = b;
                    if (SUCCEEDED(Call<HRESULT>(ctl.p, 20, &b))) n.canSeek = b;
                }
            }
            Obj tl;
            if (SUCCEEDED(Call<HRESULT>(session, 8, tl.Out())) && tl) {
                INT64 start = 0, end = 0, pos = 0, updated = 0;
                Call<HRESULT>(tl.p, 6, &start);
                Call<HRESULT>(tl.p, 7, &end);
                Call<HRESULT>(tl.p, 10, &pos);
                Call<HRESULT>(tl.p, 11, &updated);
                n.duration = end > start ? (end - start) / 1e7 : 0;
                n.position = (pos - start) / 1e7;
                // Players report the position only now and then; move it on to now.
                FILETIME ft;
                GetSystemTimeAsFileTime(&ft);
                const INT64 nowFt = (static_cast<INT64>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
                if (n.playing && updated > 0 && nowFt > updated && nowFt - updated < 36000000000LL) n.position += (nowFt - updated) / 1e7;
            }
            n.positionAt = mc::Now();
            key = n.app + L"|" + n.title + L"|" + n.artist + L"|" + n.album;
        }

        // A new song: load its art (outside the lock, it can take a moment).
        Art art;
        bool artChanged = false;
        if (key != artKey_) {
            artKey_ = key;
            artChanged = true;
            if (thumb && g_rt.StreamOverRAS) {
                Obj op;
                Call<HRESULT>(thumb.p, 6, op.Out()); // OpenReadAsync
                Obj ras = AwaitObj(std::move(op));
                ComPtr<IStream> stream;
                if (ras && SUCCEEDED(g_rt.StreamOverRAS(static_cast<IUnknown*>(ras.p), IID_PPV_ARGS(&stream)))) {
                    if (!DecodeArt(stream.Get(), art)) art = Art{};
                }
            }
        }

        bool post = false;
        {
            std::lock_guard<std::mutex> lock(g_m);
            if (g_test) return;
            const NowPlaying& o = g_now;
            post = o.has != n.has || o.title != n.title || o.artist != n.artist || o.playing != n.playing || o.duration != n.duration ||
                   o.canNext != n.canNext || o.canPrev != n.canPrev || std::abs(o.Position(n.positionAt) - n.position) > 1.5;
            n.artGen = g_now.artGen;
            if (artChanged) {
                art.gen = ++n.artGen;
                g_art = std::move(art);
                post = true;
            }
            g_now = n;
        }
        if (post) Post();
    }

    Obj manager_;
    std::wstring artKey_ = L"\x01";
};

void StartReader() {
    // Caller holds g_m.
    if (g_readerStarted) return;
    g_readerStarted = true;
    std::thread([] {
        crash::Guard("media", L"Now Playing music info", [] {
            Reader r;
            r.Run();
        });
    }).detach();
}

// ---- Visualizer --------------------------------------------------------------------------------

std::mutex g_vm;
std::condition_variable g_vcv;
int g_listeners = 0;
std::array<float, kBands> g_levels{};
std::atomic<bool> g_hearing{false};
bool g_vstarted = false;

void Fft(std::vector<std::complex<float>>& a) {
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1) {
        const float ang = -2.0f * 3.14159265f / static_cast<float>(len);
        const std::complex<float> wl(std::cos(ang), std::sin(ang));
        for (size_t i = 0; i < n; i += len) {
            std::complex<float> w(1, 0);
            for (size_t k = 0; k < len / 2; ++k) {
                const auto u = a[i + k], v = a[i + k + len / 2] * w;
                a[i + k] = u + v;
                a[i + k + len / 2] = u - v;
                w *= wl;
            }
        }
    }
}

void ListenLoop() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const size_t N = 1024;
    std::vector<float> ring(N, 0.0f);
    size_t ringAt = 0;
    std::vector<std::complex<float>> buf(N);
    std::array<float, kBands> smooth{};
    for (;;) {
        {
            std::unique_lock<std::mutex> lock(g_vm);
            g_vcv.wait(lock, [] { return g_listeners > 0; });
        }
        // Open a loopback capture of the default output device.
        ComPtr<IMMDeviceEnumerator> en;
        ComPtr<IMMDevice> dev;
        ComPtr<IAudioClient> client;
        ComPtr<IAudioCaptureClient> cap;
        WAVEFORMATEX* fmt = nullptr;
        bool ok = SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en))) &&
                  SUCCEEDED(en->GetDefaultAudioEndpoint(eRender, eConsole, &dev)) &&
                  SUCCEEDED(dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(client.GetAddressOf()))) &&
                  SUCCEEDED(client->GetMixFormat(&fmt)) &&
                  SUCCEEDED(client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK, 200000, 0, fmt, nullptr)) &&
                  SUCCEEDED(client->GetService(IID_PPV_ARGS(&cap))) && SUCCEEDED(client->Start());
        bool isFloat = false;
        int channels = 1, bits = 16;
        float rate = 48000;
        if (fmt) {
            channels = std::max<int>(1, fmt->nChannels);
            bits = fmt->wBitsPerSample;
            rate = static_cast<float>(fmt->nSamplesPerSec);
            isFloat = fmt->wFormatTag == WAVE_FORMAT_IEEE_FLOAT ||
                      (fmt->wFormatTag == WAVE_FORMAT_EXTENSIBLE &&
                       reinterpret_cast<WAVEFORMATEXTENSIBLE*>(fmt)->SubFormat == kSubtypeFloat);
        }
        g_hearing = ok;
        // Band edges, spaced evenly on a log scale from 40 Hz to 14 kHz.
        int edges[kBands + 1];
        for (int b = 0; b <= kBands; ++b) {
            const float f = 40.0f * std::pow(14000.0f / 40.0f, static_cast<float>(b) / kBands);
            edges[b] = std::max(1, std::min(static_cast<int>(N / 2 - 1), static_cast<int>(f * N / rate)));
        }
        for (int b = 1; b <= kBands; ++b) edges[b] = std::max(edges[b], edges[b - 1] + 1);
        while (true) {
            {
                std::lock_guard<std::mutex> lock(g_vm);
                if (g_listeners <= 0) break;
            }
            if (ok) {
                UINT32 packet = 0;
                while (SUCCEEDED(cap->GetNextPacketSize(&packet)) && packet > 0) {
                    BYTE* data = nullptr;
                    UINT32 frames = 0;
                    DWORD flags = 0;
                    if (FAILED(cap->GetBuffer(&data, &frames, &flags, nullptr, nullptr))) {
                        ok = false;
                        break;
                    }
                    for (UINT32 i = 0; i < frames; ++i) {
                        float s = 0;
                        if (!(flags & AUDCLNT_BUFFERFLAGS_SILENT) && data) {
                            for (int c = 0; c < channels; ++c) {
                                const size_t idx = static_cast<size_t>(i) * channels + c;
                                if (isFloat && bits == 32) s += reinterpret_cast<float*>(data)[idx];
                                else if (bits == 16) s += reinterpret_cast<int16_t*>(data)[idx] / 32768.0f;
                                else if (bits == 32) s += reinterpret_cast<int32_t*>(data)[idx] / 2147483648.0f;
                            }
                            s /= static_cast<float>(channels);
                        }
                        ring[ringAt] = s;
                        ringAt = (ringAt + 1) % N;
                    }
                    cap->ReleaseBuffer(frames);
                }
                if (!ok) g_hearing = false;
            }
            // Spectrum of the newest N samples, with a Hann window.
            for (size_t i = 0; i < N; ++i) {
                const float w = 0.5f - 0.5f * std::cos(2 * 3.14159265f * i / (N - 1));
                buf[i] = std::complex<float>(ring[(ringAt + i) % N] * w, 0);
            }
            Fft(buf);
            std::array<float, kBands> lv{};
            for (int b = 0; b < kBands; ++b) {
                float peak = 0;
                for (int k = edges[b]; k < edges[b + 1]; ++k) peak = std::max(peak, std::abs(buf[k]));
                const float db = 20.0f * std::log10(peak / (N / 4.0f) + 1e-6f);
                // Higher bands carry less energy; tilt them up so the bars look even.
                const float tilt = 9.0f * b / kBands;
                lv[b] = mc::Clamp((db + tilt + 58.0f) / 52.0f, 0, 1);
            }
            for (int b = 0; b < kBands; ++b) {
                // Rise at once, fall gently.
                smooth[b] = lv[b] > smooth[b] ? lv[b] : smooth[b] * 0.86f + lv[b] * 0.14f;
            }
            {
                std::lock_guard<std::mutex> lock(g_vm);
                g_levels = smooth;
            }
            Sleep(15);
            if (!ok) {
                // No device or it went away (headphones unplugged): fade out and try again soon.
                for (auto& v : smooth) v *= 0.8f;
                Sleep(500);
                break;
            }
        }
        if (client) client->Stop();
        if (fmt) CoTaskMemFree(fmt);
        g_hearing = false;
        {
            std::lock_guard<std::mutex> lock(g_vm);
            if (g_listeners <= 0) {
                g_levels = {};
                smooth = {};
            }
        }
    }
}

} // namespace

void SetNotifyWindow(HWND hwnd) {
    std::lock_guard<std::mutex> lock(g_m);
    g_notify = hwnd;
}

void Watch(bool on) {
    {
        std::lock_guard<std::mutex> lock(g_m);
        g_watchers = std::max(0, g_watchers + (on ? 1 : -1));
        if (on) g_refresh = true;
        StartReader();
    }
    g_cv.notify_all();
}

void Background(bool on) {
    {
        std::lock_guard<std::mutex> lock(g_m);
        if (g_background == on) return;
        g_background = on;
        if (on) {
            g_refresh = true;
            StartReader();
        }
    }
    g_cv.notify_all();
}

void Touch() {
    bool wake;
    {
        std::lock_guard<std::mutex> lock(g_m);
        // Wake the reader only when it was asleep; otherwise just keep it polling.
        wake = g_watchers == 0 && mc::Now() >= g_touchUntil;
        g_touchUntil = mc::Now() + 3.0;
        if (wake) g_refresh = true;
        StartReader();
    }
    if (wake) g_cv.notify_all();
}

void Refresh() {
    {
        std::lock_guard<std::mutex> lock(g_m);
        g_refresh = true;
        StartReader();
    }
    g_cv.notify_all();
}

NowPlaying Current() {
    std::lock_guard<std::mutex> lock(g_m);
    return g_now;
}

Art CurrentArt() {
    std::lock_guard<std::mutex> lock(g_m);
    return g_art;
}

bool Available() { return g_available || g_test; }

int PickSession(const std::vector<Source>& list, int current, const std::wstring& chosen) {
    if (list.empty()) return -1;
    if (!chosen.empty()) {
        int first = -1;
        for (size_t i = 0; i < list.size(); ++i)
            if (list[i].app == chosen) {
                if (list[i].playing) return static_cast<int>(i); // two tabs of one browser: the one playing
                if (first < 0) first = static_cast<int>(i);
            }
        if (first >= 0) return first;
    }
    if (current >= 0 && current < static_cast<int>(list.size()) && list[static_cast<size_t>(current)].playing) return current;
    for (size_t i = 0; i < list.size(); ++i)
        if (list[i].playing) return static_cast<int>(i);
    return current >= 0 && current < static_cast<int>(list.size()) ? current : 0;
}

std::vector<Source> Sources() {
    std::lock_guard<std::mutex> lock(g_m);
    return g_sources;
}

std::wstring Chosen() {
    std::lock_guard<std::mutex> lock(g_m);
    return g_chosen;
}

void Choose(const std::wstring& app) {
    {
        std::lock_guard<std::mutex> lock(g_m);
        g_chosen = app;
        if (g_test) {
            // Show the picked app at once, so the self-test and snapshots see the change.
            if (!app.empty()) g_now.app = app;
            Post();
            return;
        }
        g_refresh = true;
        StartReader();
    }
    g_cv.notify_all();
}

void SetTestSources(const std::vector<Source>& list) {
    std::lock_guard<std::mutex> lock(g_m);
    g_sources = list;
    Post();
}

void Send(Command c) {
    {
        std::lock_guard<std::mutex> lock(g_m);
        if (g_test) {
            if (c == Command::PlayPause) {
                g_now.position = g_now.Position(mc::Now());
                g_now.positionAt = mc::Now();
                g_now.playing = !g_now.playing;
            }
            Post();
            return;
        }
        // Show the new state at once; the reader confirms it a moment later.
        if (c == Command::PlayPause && g_now.has) {
            g_now.position = g_now.Position(mc::Now());
            g_now.positionAt = mc::Now();
            g_now.playing = !g_now.playing;
        }
        g_cmds.push_back({c, 0});
        StartReader();
    }
    g_cv.notify_all();
    Post();
}

void Seek(double seconds) {
    {
        std::lock_guard<std::mutex> lock(g_m);
        g_now.position = seconds;
        g_now.positionAt = mc::Now();
        if (g_test) {
            Post();
            return;
        }
        g_cmds.push_back({kSeek, seconds});
        StartReader();
    }
    g_cv.notify_all();
}

void Listen(bool on) {
    {
        std::lock_guard<std::mutex> lock(g_vm);
        g_listeners = std::max(0, g_listeners + (on ? 1 : -1));
        if (!g_vstarted && on) {
            g_vstarted = true;
            std::thread([] { crash::Guard("visualizer", L"Music audio bars", ListenLoop); }).detach();
        }
    }
    g_vcv.notify_all();
}

std::array<float, kBands> Levels() {
    std::lock_guard<std::mutex> lock(g_vm);
    return g_levels;
}

bool Hearing() { return g_hearing; }

void SetTestSong(bool on) {
    std::lock_guard<std::mutex> lock(g_m);
    g_test = on;
    if (!on) {
        g_sources.clear();
        g_chosen.clear();
        return;
    }
    NowPlaying n;
    n.has = true;
    n.title = L"Midnight City Lights";
    n.artist = L"Nova Lane";
    n.album = L"After Hours";
    n.app = L"Spotify.exe";
    n.playing = true;
    n.canNext = n.canPrev = n.canSeek = true;
    n.duration = 214;
    n.position = 83;
    n.positionAt = mc::Now();
    n.artGen = g_now.artGen + 1;
    g_now = n;
    TestArt(g_art);
    g_art.gen = n.artGen;
    Post();
}

} // namespace media
