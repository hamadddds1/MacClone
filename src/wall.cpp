#include "wall.h"

#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>

#include "common.h"

using Microsoft::WRL::ComPtr;

namespace wall {

namespace {

struct Key {
    int minute;
    uint32_t top, horizon, farHill, nearHill, glow;  // 0xRRGGBB
    float night;
};

// The sky through a day: deep night, dawn, a clear morning and noon, a warm afternoon, sunset, dusk.
const Key kKeys[] = {
    {0, 0x0B1026, 0x1B2747, 0x1A2240, 0x0E1530, 0xC8D2F0, 1.0f},
    {300, 0x0E1532, 0x2A2F57, 0x1C2444, 0x10172F, 0xC8D2F0, 1.0f},
    {360, 0x283A78, 0x9C6A8C, 0x4E4A78, 0x2A2A4E, 0xFFB27A, 0.35f},
    {420, 0x4A74C0, 0xF4B183, 0x7A7AA6, 0x3D4A78, 0xFFD3A0, 0.0f},
    {540, 0x4F8BD6, 0xC4DDF2, 0x7FA2CC, 0x47699A, 0xFFF4DE, 0.0f},
    {720, 0x2F7FE0, 0xA9D2F5, 0x6E9BCF, 0x3C6699, 0xFFFFF2, 0.0f},
    {960, 0x3C78C8, 0xE6D4B4, 0x7896C0, 0x405F8E, 0xFFE7C0, 0.0f},
    {1065, 0x3B4A93, 0xF39A62, 0x8A6A8E, 0x3F3A62, 0xFFB070, 0.0f},
    {1110, 0x2A2D6E, 0xE07A5E, 0x5E4672, 0x2C2448, 0xFF9A66, 0.25f},
    {1170, 0x141A45, 0x5A3F6E, 0x2A2A52, 0x161A36, 0xC8D2F0, 0.8f},
    {1260, 0x0B1026, 0x1B2747, 0x1A2240, 0x0E1530, 0xC8D2F0, 1.0f},
};
constexpr int kKeyCount = sizeof(kKeys) / sizeof(kKeys[0]);

struct F3 {
    float r, g, b;
};
F3 Hex(uint32_t v) { return {float((v >> 16) & 255), float((v >> 8) & 255), float(v & 255)}; }
F3 Mix(F3 a, F3 b, float t) { return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t}; }
uint32_t MixHex(uint32_t a, uint32_t b, float t) {
    const F3 m = Mix(Hex(a), Hex(b), t);
    return (uint32_t(m.r + 0.5f) << 16) | (uint32_t(m.g + 0.5f) << 8) | uint32_t(m.b + 0.5f);
}
COLORREF Ref(uint32_t v) { return RGB((v >> 16) & 255, (v >> 8) & 255, v & 255); }
F3 FromRef(COLORREF c) { return {float(GetRValue(c)), float(GetGValue(c)), float(GetBValue(c))}; }

const float kPi = 3.14159265f;

}  // namespace

int MinuteOfDay(time_t now) {
    tm t = {};
    localtime_s(&t, &now);
    return t.tm_hour * 60 + t.tm_min;
}

Colors SkyAt(int minute) {
    minute = ((minute % 1440) + 1440) % 1440;
    int k = kKeyCount - 1;
    for (int i = 0; i < kKeyCount; ++i)
        if (kKeys[i].minute <= minute) k = i;
    const Key& a = kKeys[k];
    const Key& b = kKeys[(k + 1) % kKeyCount];
    const int span = ((b.minute - a.minute) + 1440) % 1440;
    const float t = span ? float((minute - a.minute + 1440) % 1440) / float(span) : 0.0f;
    // Ease, so the sky lingers at each look and turns smoothly between them.
    const float e = t * t * (3 - 2 * t);
    Colors c;
    c.top = Ref(MixHex(a.top, b.top, e));
    c.horizon = Ref(MixHex(a.horizon, b.horizon, e));
    c.farHill = Ref(MixHex(a.farHill, b.farHill, e));
    c.nearHill = Ref(MixHex(a.nearHill, b.nearHill, e));
    c.glow = Ref(MixHex(a.glow, b.glow, e));
    c.night = a.night + (b.night - a.night) * e;
    return c;
}

IconPixels RenderSky(int w, int h, int minute) {
    IconPixels img;
    if (w <= 0 || h <= 0) return img;
    img.w = w, img.h = h;
    img.px.assign(size_t(w) * h * 4, 255);
    minute = ((minute % 1440) + 1440) % 1440;
    const Colors c = SkyAt(minute);
    const F3 top = FromRef(c.top), hor = FromRef(c.horizon), farHill = FromRef(c.farHill), nearHill = FromRef(c.nearHill), glow = FromRef(c.glow);
    const float H = float(h), W = float(w);
    const float horizonY = 0.70f * H;

    // Hills: two soft layers.
    std::vector<float> farY(w), nearY(w);
    for (int x = 0; x < w; ++x) {
        const float u = float(x) / W * 2 * kPi;
        farY[x] = H * (0.60f + 0.040f * std::sin(u * 1.3f + 0.7f) + 0.022f * std::sin(u * 3.1f + 2.1f) + 0.008f * std::sin(u * 7.3f));
        nearY[x] = H * (0.77f + 0.050f * std::sin(u * 0.9f + 2.4f) + 0.020f * std::sin(u * 2.7f + 0.3f) + 0.006f * std::sin(u * 6.1f + 1.0f));
    }

    // Sun by day (06:00 to 18:30), moon by night (19:00 to 05:30), on an arc over the hills.
    bool hasBody = false, isSun = false;
    float bx = 0, by = 0;
    if (minute >= 360 && minute <= 1110) {
        const float p = float(minute - 360) / 750.0f;
        hasBody = isSun = true;
        bx = W * (0.12f + 0.76f * p), by = horizonY - std::sin(kPi * p) * 0.50f * H;
    } else {
        const int m = (minute - 1140 + 1440) % 1440;
        if (m <= 630) {
            const float p = float(m) / 630.0f;
            hasBody = true;
            bx = W * (0.15f + 0.70f * p), by = horizonY - std::sin(kPi * p) * 0.42f * H;
        }
    }
    const float core = (isSun ? 0.034f : 0.026f) * H;
    const float spread = (isSun ? 0.21f : 0.14f) * H;
    const float glowAmt = isSun ? 0.40f : 0.22f;

    static const float kBayer[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
    auto put = [&](uint8_t* p, F3 v, int x, int y) {
        const float d = (kBayer[(y & 3) * 4 + (x & 3)] + 0.5f) / 16.0f - 0.5f;
        p[0] = uint8_t(std::clamp(v.b + d + 0.5f, 0.0f, 255.0f));
        p[1] = uint8_t(std::clamp(v.g + d + 0.5f, 0.0f, 255.0f));
        p[2] = uint8_t(std::clamp(v.r + d + 0.5f, 0.0f, 255.0f));
        p[3] = 255;
    };
    auto glowAt = [&](float x, float y, float& disc) {
        disc = 0;
        if (!hasBody) return 0.0f;
        const float dx = x - bx, dy = y - by;
        const float d = std::sqrt(dx * dx + dy * dy);
        disc = std::clamp(core - d + 0.75f, 0.0f, 1.0f);
        const float q = d / spread;
        return q > 3.2f ? 0.0f : glowAmt * std::exp(-q * q);
    };

    for (int y = 0; y < h; ++y) {
        const float fy = float(y) + 0.5f;
        const float t = std::pow(std::clamp(fy / horizonY, 0.0f, 1.0f), 1.35f);
        const F3 sky = Mix(top, hor, t);
        // The near hills get darker toward the bottom.
        uint8_t* row = img.px.data() + size_t(y) * w * 4;
        for (int x = 0; x < w; ++x) {
            const float fx = float(x) + 0.5f;
            float disc = 0;
            const float g = glowAt(fx, fy, disc);
            F3 v = sky;
            v = {v.r + glow.r * g, v.g + glow.g * g, v.b + glow.b * g};
            if (disc > 0) {
                const F3 body = isSun ? F3{255, 250, 236} : F3{236, 240, 252};
                v = Mix(v, body, disc);
            }
            // Far hills, with a little haze of the horizon color and of the glow.
            const float farCover = std::clamp(fy - farY[x] + 0.5f, 0.0f, 1.0f);
            if (farCover > 0) {
                const float depth = std::clamp((fy - farY[x]) / (0.18f * H), 0.0f, 1.0f);
                F3 f = Mix(Mix(farHill, hor, 0.22f * (1 - depth)), farHill, 0.0f);
                f = {f.r + glow.r * g * 0.30f, f.g + glow.g * g * 0.30f, f.b + glow.b * g * 0.30f};
                v = Mix(v, f, farCover);
            }
            const float nearCover = std::clamp(fy - nearY[x] + 0.5f, 0.0f, 1.0f);
            if (nearCover > 0) {
                const float depth = std::clamp((fy - nearY[x]) / (0.25f * H), 0.0f, 1.0f);
                const F3 n = Mix(nearHill, F3{nearHill.r * 0.72f, nearHill.g * 0.72f, nearHill.b * 0.76f}, depth);
                v = Mix(v, n, nearCover);
            }
            put(row + size_t(x) * 4, v, x, y);
        }
    }

    // Stars, fading in with the night, only in the open sky.
    if (c.night > 0.05f) {
        uint32_t seed = 0x9E3779B9u;
        auto rnd = [&] {
            seed = seed * 1664525u + 1013904223u;
            return float(seed >> 8) / 16777216.0f;
        };
        const int count = std::clamp(w * h / 9000, 60, 600);
        for (int i = 0; i < count; ++i) {
            const int x = int(rnd() * w), y = int(rnd() * horizonY * 0.92f);
            const float bright = rnd(), twinkle = rnd();
            if (x < 0 || x >= w || y < 0 || y >= h || float(y) > farY[x] - 3) continue;
            const float fade = 1.0f - float(y) / (horizonY * 0.92f);
            const float a = c.night * (0.35f + 0.65f * bright) * (0.4f + 0.6f * fade);
            const int r = (twinkle > 0.93f && h >= 600) ? 1 : 0;
            for (int yy = y - r; yy <= y + r; ++yy)
                for (int xx = x - r; xx <= x + r; ++xx) {
                    if (xx < 0 || xx >= w || yy < 0 || yy >= h) continue;
                    const float k = (xx == x && yy == y) ? a : a * 0.35f;
                    uint8_t* p = img.px.data() + (size_t(yy) * w + xx) * 4;
                    for (int ch = 0; ch < 3; ++ch) p[ch] = uint8_t(std::min(255.0f, p[ch] + (255 - p[ch]) * k));
                }
        }
    }
    return img;
}

std::vector<std::wstring> FolderPictures(const std::wstring& dir) {
    std::vector<std::wstring> out;
    if (dir.empty()) return out;
    WIN32_FIND_DATAW fd;
    HANDLE f = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (f == INVALID_HANDLE_VALUE) return out;
    do {
        if (fd.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_HIDDEN)) continue;
        const std::wstring n = fd.cFileName;
        if (mc::EndsWithI(n, L".jpg") || mc::EndsWithI(n, L".jpeg") || mc::EndsWithI(n, L".png") || mc::EndsWithI(n, L".bmp"))
            out.push_back(n);
    } while (FindNextFileW(f, &fd) && out.size() < 96);
    FindClose(f);
    std::sort(out.begin(), out.end(), [](const std::wstring& a, const std::wstring& b) {
        // Natural order, so "2.jpg" comes before "10.jpg".
        return CompareStringEx(LOCALE_NAME_USER_DEFAULT, SORT_DIGITSASNUMBERS | NORM_IGNORECASE, a.c_str(), -1, b.c_str(), -1, nullptr,
                               nullptr, 0) == CSTR_LESS_THAN;
    });
    for (auto& n : out) n = dir + L"\\" + n;
    return out;
}

int PickIndex(int count, int minute) {
    if (count <= 0) return -1;
    const int m = ((minute - 360) % 1440 + 1440) % 1440;
    return std::min(count - 1, m * count / 1440);
}

int SecondsToNext(int count, int minute) {
    minute = ((minute % 1440) + 1440) % 1440;
    if (count <= 0) {
        // The sky: the next multiple of kSkyStep minutes.
        return (kSkyStep - minute % kSkyStep) * 60;
    }
    if (count == 1) return 0;
    const int m = ((minute - 360) % 1440 + 1440) % 1440;
    const int idx = PickIndex(count, minute);
    // The first minute of the next slot: the smallest s with s*count/1440 > idx.
    const int next = ((idx + 1) * 1440 + count - 1) / count;
    return (next - m) * 60;
}

bool SaveJpeg(const IconPixels& img, const std::wstring& path) {
    if (img.Empty()) return false;
    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))) return false;
    ComPtr<IWICStream> stream;
    if (FAILED(wic->CreateStream(&stream)) || FAILED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE))) return false;
    ComPtr<IWICBitmapEncoder> enc;
    bool ok = SUCCEEDED(wic->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, &enc)) &&
              SUCCEEDED(enc->Initialize(stream.Get(), WICBitmapEncoderNoCache));
    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> props;
    if (ok) ok = SUCCEEDED(enc->CreateNewFrame(&frame, &props));
    if (ok && props) {
        PROPBAG2 opt = {};
        opt.pstrName = const_cast<LPOLESTR>(L"ImageQuality");
        VARIANT v;
        VariantInit(&v);
        v.vt = VT_R4;
        v.fltVal = 0.92f;
        props->Write(1, &opt, &v);
    }
    if (ok) ok = SUCCEEDED(frame->Initialize(props.Get())) && SUCCEEDED(frame->SetSize(img.w, img.h));
    WICPixelFormatGUID fmt = GUID_WICPixelFormat24bppBGR;
    if (ok) ok = SUCCEEDED(frame->SetPixelFormat(&fmt));
    if (ok) {
        ComPtr<IWICBitmap> src;
        ComPtr<IWICFormatConverter> conv;
        ok = SUCCEEDED(wic->CreateBitmapFromMemory(img.w, img.h, GUID_WICPixelFormat32bppBGRA, img.w * 4, UINT(img.px.size()),
                                                   const_cast<BYTE*>(img.px.data()), &src)) &&
             SUCCEEDED(wic->CreateFormatConverter(&conv)) &&
             SUCCEEDED(conv->Initialize(src.Get(), fmt, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)) &&
             SUCCEEDED(frame->WriteSource(conv.Get(), nullptr));
    }
    if (ok) ok = SUCCEEDED(frame->Commit()) && SUCCEEDED(enc->Commit());
    stream.Reset();
    if (!ok) DeleteFileW(path.c_str());
    return ok;
}

std::wstring Current() {
    wchar_t buf[1024] = {};
    if (!SystemParametersInfoW(SPI_GETDESKWALLPAPER, 1024, buf, 0)) return L"";
    return buf;
}

bool Set(const std::wstring& path) {
    return SystemParametersInfoW(SPI_SETDESKWALLPAPER, 0, const_cast<wchar_t*>(path.c_str()), SPIF_UPDATEINIFILE | SPIF_SENDWININICHANGE) != 0;
}

Dynamic::~Dynamic() { Join(); }

void Dynamic::Join() {
    if (worker_.joinable()) worker_.join();
}

int Dynamic::NextIn(int mode, const std::wstring& folder) const {
    const int minute = MinuteOfDay(time(nullptr));
    if (mode == kSky) return SecondsToNext(0, minute);
    if (mode == kFolder) return SecondsToNext(int(FolderPictures(folder).size()), minute);
    return 0;
}

bool Dynamic::Update(int mode, const std::wstring& folder, bool force) {
    if (mode == kOff) return true;
    if (busy_) return false;
    Join();
    const int minute = MinuteOfDay(time(nullptr));
    std::wstring key, path;
    int w = 0, h = 0, slotMinute = 0;
    if (mode == kSky) {
        for (const auto& s : mc::Screens()) {
            w = std::max<int>(w, s.rect.right - s.rect.left);
            h = std::max<int>(h, s.rect.bottom - s.rect.top);
        }
        w = std::clamp(w, 640, 3840), h = std::clamp(h, 360, 2400);
        const int slot = minute / kSkyStep;
        slotMinute = slot * kSkyStep + kSkyStep / 2;  // the middle of the slot
        key = L"sky:" + std::to_wstring(slot) + L":" + std::to_wstring(w) + L"x" + std::to_wstring(h);
        const std::wstring dir = mc::DataDir() + L"\\wallpaper";
        CreateDirectoryW(dir.c_str(), nullptr);
        path = dir + L"\\sky-" + std::to_wstring(slot) + L".jpg";
    } else {
        const auto pics = FolderPictures(folder);
        if (pics.empty()) return true;
        path = pics[PickIndex(int(pics.size()), minute)];
        key = L"dir:" + path;
    }
    if (key == lastKey_ && !force) return true;
    lastKey_ = key, lastPath_ = path;
    busy_ = true;
    worker_ = std::thread([this, mode, path, w, h, slotMinute] {
        if (mode == kSky) {
            const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            const IconPixels img = RenderSky(w, h, slotMinute);
            const bool saved = SaveJpeg(img, path);
            if (SUCCEEDED(co)) CoUninitialize();
            if (saved && Set(path)) {
                // Keep only the picture in use.
                const std::wstring dir = path.substr(0, path.find_last_of(L'\\'));
                WIN32_FIND_DATAW fd;
                HANDLE f = FindFirstFileW((dir + L"\\sky-*.jpg").c_str(), &fd);
                if (f != INVALID_HANDLE_VALUE) {
                    do {
                        const std::wstring p = dir + L"\\" + fd.cFileName;
                        if (lstrcmpiW(p.c_str(), path.c_str())) DeleteFileW(p.c_str());
                    } while (FindNextFileW(f, &fd));
                    FindClose(f);
                }
                mc::Log(L"Wallpaper: sky set (%dx%d)", w, h);
            } else {
                mc::Log(L"Wallpaper: could not set the sky");
            }
        } else {
            mc::Log(Set(path) ? L"Wallpaper: picture set" : L"Wallpaper: could not set a picture");
        }
        busy_ = false;
    });
    return true;
}

}  // namespace wall
