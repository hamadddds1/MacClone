#include "dockbg.h"

#include "config.h"
#include "gfx.h"
#include "ui.h"

#include <wincodec.h>

#include <cmath>
#include <thread>

using namespace ui;

namespace dockbg {

const wchar_t* AnimName(int i) {
    switch (i) {
    case 0: return mc::T(L"Hujan ASCII", L"ASCII Rain");
    case 1: return mc::T(L"Ombak ASCII", L"ASCII Waves");
    case 2: return mc::T(L"Bintang", L"Stars");
    case 3: return mc::T(L"Aurora", L"Aurora");
    case 4: return mc::T(L"Api ASCII", L"ASCII Fire");
    }
    return L"";
}

// ---------------------------------------------------------------------------------------------
// GIF decoding

namespace {

int MetaInt(IWICMetadataQueryReader* q, const wchar_t* name, int def) {
    if (!q) return def;
    PROPVARIANT pv;
    PropVariantInit(&pv);
    int v = def;
    if (SUCCEEDED(q->GetMetadataByName(name, &pv))) {
        switch (pv.vt) {
        case VT_UI1: v = pv.bVal; break;
        case VT_UI2: v = pv.uiVal; break;
        case VT_UI4: v = static_cast<int>(pv.ulVal); break;
        case VT_I4: v = pv.lVal; break;
        case VT_BOOL: v = pv.boolVal ? 1 : 0; break;
        default: break;
        }
    }
    PropVariantClear(&pv);
    return v;
}

// Shrinks a premultiplied canvas by s (<= 1) and crops the middle to tw x th.
IconPixels ScaleCrop(const std::vector<uint8_t>& src, int W, int H, float s, int tw, int th) {
    IconPixels out;
    out.w = tw;
    out.h = th;
    out.px.assign(static_cast<size_t>(tw) * th * 4, 0);
    const float sw = W * s, sh = H * s;
    const float ox = (sw - tw) / 2, oy = (sh - th) / 2;
    for (int y = 0; y < th; ++y) {
        const float sy0 = (y + oy) / s, sy1 = (y + oy + 1) / s;
        const int y0 = std::max(0, static_cast<int>(sy0)), y1 = std::min(H, std::max(y0 + 1, static_cast<int>(std::ceil(sy1))));
        for (int x = 0; x < tw; ++x) {
            const float sx0 = (x + ox) / s, sx1 = (x + ox + 1) / s;
            const int x0 = std::max(0, static_cast<int>(sx0)), x1 = std::min(W, std::max(x0 + 1, static_cast<int>(std::ceil(sx1))));
            unsigned acc[4] = {0, 0, 0, 0};
            unsigned n = 0;
            for (int yy = y0; yy < y1; ++yy)
                for (int xx = x0; xx < x1; ++xx) {
                    const uint8_t* p = &src[(static_cast<size_t>(yy) * W + xx) * 4];
                    acc[0] += p[0];
                    acc[1] += p[1];
                    acc[2] += p[2];
                    acc[3] += p[3];
                    ++n;
                }
            if (!n) continue;
            uint8_t* d = &out.px[(static_cast<size_t>(y) * tw + x) * 4];
            for (int k = 0; k < 4; ++k) d[k] = static_cast<uint8_t>(acc[k] / n);
        }
    }
    return out;
}

} // namespace

bool DecodeGif(const std::wstring& path, int outW, int outH, Frames& out) {
    out = Frames();
    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))) {
        out.error = mc::T(L"Pembaca gambar Windows tidak tersedia", L"The Windows image reader isn't available");
        return false;
    }
    ComPtr<IWICBitmapDecoder> dec;
    if (FAILED(wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec))) {
        out.error = mc::T(L"File tidak bisa dibuka", L"The file can't be opened");
        return false;
    }
    UINT count = 0;
    dec->GetFrameCount(&count);
    if (!count) {
        out.error = mc::T(L"File tidak berisi gambar", L"The file has no pictures");
        return false;
    }
    ComPtr<IWICMetadataQueryReader> gq;
    dec->GetMetadataQueryReader(&gq);
    int W = MetaInt(gq.Get(), L"/logscrdesc/Width", 0), H = MetaInt(gq.Get(), L"/logscrdesc/Height", 0);
    if (W <= 0 || H <= 0) {
        ComPtr<IWICBitmapFrameDecode> f0;
        UINT fw = 0, fh = 0;
        if (SUCCEEDED(dec->GetFrame(0, &f0))) f0->GetSize(&fw, &fh);
        W = static_cast<int>(fw);
        H = static_cast<int>(fh);
    }
    if (W <= 0 || H <= 0 || W > 8192 || H > 8192) {
        out.error = mc::T(L"Ukuran GIF tidak didukung", L"Unsupported GIF size");
        return false;
    }
    outW = std::max(8, outW);
    outH = std::max(8, outH);
    const float s = std::min(1.0f, std::max(static_cast<float>(outW) / W, static_cast<float>(outH) / H));
    const int tw = std::max(1, std::min(outW, static_cast<int>(W * s))), th = std::max(1, std::min(outH, static_cast<int>(H * s)));

    // Keep GPU memory modest: about 64 MB of frames at most. Extra frames are merged.
    const size_t frameBytes = static_cast<size_t>(tw) * th * 4;
    const UINT maxFrames = static_cast<UINT>(std::max<size_t>(1, std::min<size_t>(400, (64u << 20) / frameBytes)));
    const UINT step = (count + maxFrames - 1) / maxFrames;

    std::vector<uint8_t> canvas(static_cast<size_t>(W) * H * 4, 0), saved;
    std::vector<uint8_t> buf;
    int pendingDelay = 0;
    for (UINT i = 0; i < count; ++i) {
        ComPtr<IWICBitmapFrameDecode> fr;
        if (FAILED(dec->GetFrame(i, &fr))) break;
        ComPtr<IWICMetadataQueryReader> q;
        fr->GetMetadataQueryReader(&q);
        const int fl = MetaInt(q.Get(), L"/imgdesc/Left", 0), ft = MetaInt(q.Get(), L"/imgdesc/Top", 0);
        int delay = MetaInt(q.Get(), L"/grctlext/Delay", 10) * 10;
        if (delay < 20) delay = 100; // browsers treat 0 and 10 ms as 100 ms
        const int disposal = MetaInt(q.Get(), L"/grctlext/Disposal", 0);
        ComPtr<IWICFormatConverter> conv;
        if (FAILED(wic->CreateFormatConverter(&conv)) ||
            FAILED(conv->Initialize(fr.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0,
                                    WICBitmapPaletteTypeCustom)))
            break;
        UINT fw = 0, fh = 0;
        conv->GetSize(&fw, &fh);
        buf.assign(static_cast<size_t>(fw) * fh * 4, 0);
        if (FAILED(conv->CopyPixels(nullptr, fw * 4, static_cast<UINT>(buf.size()), buf.data()))) break;
        if (disposal == 3) saved = canvas;
        for (UINT y = 0; y < fh; ++y) {
            const int cy = ft + static_cast<int>(y);
            if (cy < 0 || cy >= H) continue;
            for (UINT x = 0; x < fw; ++x) {
                const int cx = fl + static_cast<int>(x);
                if (cx < 0 || cx >= W) continue;
                const uint8_t* sp = &buf[(static_cast<size_t>(y) * fw + x) * 4];
                uint8_t* dp = &canvas[(static_cast<size_t>(cy) * W + cx) * 4];
                if (sp[3] == 255) {
                    memcpy(dp, sp, 4);
                } else if (sp[3]) {
                    const unsigned inv = 255 - sp[3];
                    for (int k = 0; k < 4; ++k) dp[k] = static_cast<uint8_t>(sp[k] + dp[k] * inv / 255);
                }
            }
        }
        pendingDelay += delay;
        if (i % step == 0 || i + 1 == count) {
            out.frames.push_back(ScaleCrop(canvas, W, H, s, tw, th));
            out.delayMs.push_back(pendingDelay);
            pendingDelay = 0;
        }
        // Prepare the canvas for the next frame.
        if (disposal == 2) {
            for (UINT y = 0; y < fh; ++y) {
                const int cy = ft + static_cast<int>(y);
                if (cy < 0 || cy >= H) continue;
                for (UINT x = 0; x < fw; ++x) {
                    const int cx = fl + static_cast<int>(x);
                    if (cx >= 0 && cx < W) memset(&canvas[(static_cast<size_t>(cy) * W + cx) * 4], 0, 4);
                }
            }
        } else if (disposal == 3 && !saved.empty()) {
            canvas.swap(saved);
        }
    }
    if (out.frames.empty()) {
        out.error = mc::T(L"GIF tidak bisa dibaca", L"The GIF can't be read");
        return false;
    }
    return true;
}

// ---------------------------------------------------------------------------------------------
// Background

void Background::Configure(const Config& c, HWND notify, int widthPx, int heightPx) {
    mode_ = c.dockBg;
    anim_ = c.dockAnim;
    fps_ = c.dockBgFps;
    opacity_ = c.dockBgOpacity / 100.0f;
    if (mode_ != 1) {
        // Free the GIF when it isn't shown.
        if (!bmps_.empty() || !cpu_.frames.empty()) {
            bmps_.clear();
            cpu_ = Frames();
            delays_.clear();
            gifPath_.clear();
        }
        return;
    }
    // Decode again only for a new file or a much bigger dock.
    if (c.dockGif == gifPath_ && widthPx <= gifW_ * 1.25 && heightPx <= gifH_ * 1.25 && (loading_ || !bmps_.empty() || !error_.empty()))
        return;
    gifPath_ = c.dockGif;
    gifW_ = widthPx;
    gifH_ = heightPx;
    bmps_.clear();
    cpu_ = Frames();
    delays_.clear();
    error_.clear();
    if (gifPath_.empty()) {
        error_ = mc::T(L"Belum ada GIF yang dipilih", L"No GIF picked yet");
        return;
    }
    loading_ = true;
    auto shared = std::make_shared<Shared>();
    pending_ = shared;
    const std::wstring path = gifPath_;
    std::thread([shared, path, notify, widthPx, heightPx] {
        const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        Frames f;
        DecodeGif(path, widthPx, heightPx, f);
        {
            std::lock_guard<std::mutex> lock(shared->mu);
            shared->result = std::move(f);
            shared->ready = true;
        }
        if (SUCCEEDED(co)) CoUninitialize();
        PostMessageW(notify, WM_MC_DOCKBG, 0, 0);
    }).detach();
}

void Background::OnLoaded() {
    if (!pending_) return;
    std::lock_guard<std::mutex> lock(pending_->mu);
    if (!pending_->ready) return;
    cpu_ = std::move(pending_->result);
    pending_.reset();
    loading_ = false;
    error_ = cpu_.error;
    delays_ = cpu_.delayMs;
    bmps_.clear();
    frame_ = 0;
    frameStart_ = Gfx::Get().FrameNow();
}

double Background::FrameInterval() const {
    if (mode_ == 1) {
        if (delays_.size() <= 1) return 1.0; // a still picture
        return std::max(0.02, delays_[frame_ % delays_.size()] / 1000.0);
    }
    return 1.0 / std::max(1, fps_);
}

std::wstring Background::Status() const {
    if (mode_ != 1) return L"";
    if (loading_) return mc::T(L"Memuat GIF…", L"Loading GIF…");
    if (!error_.empty()) return error_;
    if (!delays_.empty())
        return std::to_wstring(delays_.size()) + mc::T(L" frame dimuat", L" frames loaded");
    return L"";
}

void Background::Draw(ID2D1DeviceContext* dc, const D2D1_RECT_F& r, float radius, float scale, double now, bool dark) {
    if (mode_ == 0) return;
    ComPtr<ID2D1RoundedRectangleGeometry> geo;
    Gfx::Get().Factory()->CreateRoundedRectangleGeometry(D2D1::RoundedRect(r, radius, radius), &geo);
    if (!geo) return;
    D2D1_LAYER_PARAMETERS1 lp = D2D1::LayerParameters1(r, geo.Get(), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                                       D2D1::IdentityMatrix(), opacity_);
    dc->PushLayer(lp, nullptr);
    if (mode_ == 1) DrawGif(dc, r, now);
    else DrawBuiltIn(dc, r, scale, now, dark);
    dc->PopLayer();
}

void Background::DrawGif(ID2D1DeviceContext* dc, const D2D1_RECT_F& r, double now) {
    if (bmpGen_ != Gfx::Get().Generation() && !bmps_.empty()) {
        // The GPU was reset: the bitmaps are gone and the CPU copy was freed, so decode again.
        bmps_.clear();
        gifW_ = 0;
        return;
    }
    if (bmps_.empty() && !cpu_.frames.empty()) {
        for (const auto& f : cpu_.frames) bmps_.push_back(Gfx::Get().MakeBitmap(f));
        bmpGen_ = Gfx::Get().Generation();
        cpu_.frames.clear();
        cpu_.frames.shrink_to_fit();
    }
    if (bmps_.empty()) return;
    // Advance by time, so frames keep their own delays even if the dock redraws more often.
    if (delays_.size() > 1) {
        int guard = 0;
        while (now - frameStart_ >= delays_[frame_] / 1000.0 && guard++ < 1000) {
            frameStart_ += delays_[frame_] / 1000.0;
            frame_ = (frame_ + 1) % static_cast<int>(delays_.size());
        }
        if (now - frameStart_ > 2.0) frameStart_ = now; // after a long pause
    }
    ID2D1Bitmap1* b = bmps_[std::min<size_t>(frame_, bmps_.size() - 1)].Get();
    if (!b) return;
    const D2D1_SIZE_F sz = b->GetSize();
    const float rw = r.right - r.left, rh = r.bottom - r.top;
    const float s = std::max(rw / sz.width, rh / sz.height);
    const float w = sz.width * s, h = sz.height * s;
    const float x = r.left + (rw - w) / 2, y = r.top + (rh - h) / 2;
    dc->DrawBitmap(b, D2D1::RectF(x, y, x + w, y + h), 1.0f, D2D1_INTERPOLATION_MODE_LINEAR);
}

namespace {
uint32_t Next(uint32_t& s) {
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return s;
}
float Rand01(uint32_t& s) { return (Next(s) & 0xFFFFFF) / 16777216.0f; }
const wchar_t kRainChars[] = L"01<>/\\|=+*#%@$&{}[]?!~^:;";
const wchar_t kRamp[] = L" .:-=+*#%@";
const wchar_t kFire[] = L" .:*sS#$";
} // namespace

void Background::DrawBuiltIn(ID2D1DeviceContext* dc, const D2D1_RECT_F& r, float scale, double now, bool dark) {
    (void)dark;
    const float rw = r.right - r.left, rh = r.bottom - r.top;
    // A dark base makes the animation readable on light glass too.
    dc->FillRectangle(r, Gfx::Get().Brush(Rgba(8, 10, 22, 0.55f)));
    const D2D1_COLOR_F acc = Th().accent;
    const float fpx = std::round(10.5f * scale);
    if (!font_ || fontPx_ != fpx) {
        font_.Reset();
        Gfx::Get().DWrite()->CreateTextFormat(L"Consolas", nullptr, DWRITE_FONT_WEIGHT_BOLD, DWRITE_FONT_STYLE_NORMAL,
                                               DWRITE_FONT_STRETCH_NORMAL, fpx, L"", &font_);
        if (font_) font_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        fontPx_ = fpx;
    }
    const float cw = fpx * 0.55f, ch = fpx * 1.05f;
    const int cols = std::max(1, static_cast<int>(rw / cw) + 1), rows = std::max(1, static_cast<int>(rh / ch) + 1);
    if (cols != cols_ || rows != rows_ || stateFor_ != anim_) {
        cols_ = cols;
        rows_ = rows;
        stateFor_ = anim_;
        state_.clear();
        chars_.assign(static_cast<size_t>(cols) * rows, L' ');
        for (auto& c : chars_) c = kRainChars[Next(rng_) % (std::size(kRainChars) - 1)];
        if (anim_ == 0) {
            for (int x = 0; x < cols; ++x) {
                state_.push_back(-Rand01(rng_) * rows * 3); // head row
                state_.push_back(0.4f + Rand01(rng_) * 0.9f); // speed (rows per step)
                state_.push_back(2 + Rand01(rng_) * (rows + 2)); // trail length
            }
        } else if (anim_ == 2) {
            for (int i = 0; i < 70; ++i) {
                state_.push_back(Rand01(rng_));
                state_.push_back(Rand01(rng_));
                state_.push_back(0.15f + Rand01(rng_) * 0.85f);
            }
        } else if (anim_ == 4) {
            state_.assign(static_cast<size_t>(cols) * (rows + 1), 0.0f);
        }
        lastStep_ = now;
    }
    // Steps happen at the frame cap, whatever the redraw rate.
    int steps = static_cast<int>((now - lastStep_) * fps_);
    if (steps > 0) lastStep_ += steps / static_cast<double>(fps_);
    if (steps > 3) {
        steps = 3;
        lastStep_ = now;
    }
    const float t = static_cast<float>(std::fmod(now, 3600.0));

    auto drawLayer = [&](const std::vector<std::wstring>& lines, D2D1_COLOR_F c) {
        if (!font_) return;
        ID2D1SolidColorBrush* b = Gfx::Get().Brush(c);
        for (int y = 0; y < rows; ++y) {
            const std::wstring& s = lines[y];
            if (s.find_first_not_of(L' ') == std::wstring::npos) continue;
            dc->DrawTextW(s.c_str(), static_cast<UINT32>(s.size()), font_.Get(),
                          D2D1::RectF(r.left, r.top + y * ch - 1, r.right + cw * 2, r.top + (y + 1) * ch + 2), b,
                          D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
    };

    if (anim_ == 0) { // ASCII rain
        for (int s = 0; s < steps; ++s)
            for (int x = 0; x < cols; ++x) {
                float& head = state_[x * 3];
                head += state_[x * 3 + 1];
                if (head - state_[x * 3 + 2] > rows) {
                    head = -Rand01(rng_) * rows * 2;
                    state_[x * 3 + 1] = 0.4f + Rand01(rng_) * 0.9f;
                }
                if ((Next(rng_) & 7) == 0)
                    chars_[(Next(rng_) % rows) * cols + x] = kRainChars[Next(rng_) % (std::size(kRainChars) - 1)];
            }
        std::vector<std::wstring> head(rows, std::wstring(cols, L' ')), mid = head, tail = head;
        for (int x = 0; x < cols; ++x) {
            const float hd = state_[x * 3], len = state_[x * 3 + 2];
            for (int y = 0; y < rows; ++y) {
                const float d = hd - y;
                if (d < 0 || d > len) continue;
                const wchar_t c = chars_[y * cols + x];
                if (d < 1) head[y][x] = c;
                else if (d < len * 0.5f) mid[y][x] = c;
                else tail[y][x] = c;
            }
        }
        drawLayer(tail, Alpha(acc, 0.35f));
        drawLayer(mid, Alpha(acc, 0.85f));
        drawLayer(head, Rgba(235, 245, 255, 0.95f));
    } else if (anim_ == 1) { // ASCII waves
        std::vector<std::wstring> lo(rows, std::wstring(cols, L' ')), hi = lo;
        for (int y = 0; y < rows; ++y)
            for (int x = 0; x < cols; ++x) {
                const float v = std::sin(x * 0.22f + t * 1.6f) + std::sin(y * 0.9f - t * 1.1f) +
                                std::sin((x * 0.6f + y * 2.0f) * 0.18f + t * 0.8f);
                const float n = (v + 3) / 6; // 0..1
                const int idx = mc::Clamp(static_cast<int>(n * 10), 0, 9);
                (idx >= 6 ? hi : lo)[y][x] = kRamp[idx];
            }
        drawLayer(lo, Alpha(acc, 0.55f));
        drawLayer(hi, Rgba(200, 235, 255, 0.9f));
    } else if (anim_ == 2) { // stars drifting left
        const float dt = steps / static_cast<float>(fps_);
        for (size_t i = 0; i + 2 < state_.size(); i += 3) {
            float& x = state_[i];
            const float z = state_[i + 2];
            x -= z * 0.06f * dt;
            if (x < 0) {
                x += 1;
                state_[i + 1] = Rand01(rng_);
            }
            const float tw = 0.6f + 0.4f * std::sin(t * (1.5f + z * 3) + i);
            FillCircle(dc, r.left + x * rw, r.top + state_[i + 1] * rh, (0.5f + z * 1.3f) * scale, Rgba(255, 255, 255, z * tw));
        }
    } else if (anim_ == 3) { // aurora
        if (blobGen_ != Gfx::Get().Generation() || !blobs_[0]) {
            const D2D1_COLOR_F cols3[3] = {Rgba(80, 255, 170), Rgba(120, 90, 255), Rgba(40, 190, 255)};
            for (int i = 0; i < 3; ++i) {
                blobs_[i].Reset();
                D2D1_GRADIENT_STOP st[2] = {{0.0f, Alpha(cols3[i], 0.75f)}, {1.0f, Alpha(cols3[i], 0.0f)}};
                ComPtr<ID2D1GradientStopCollection> coll;
                dc->CreateGradientStopCollection(st, 2, &coll);
                if (coll)
                    dc->CreateRadialGradientBrush(D2D1::RadialGradientBrushProperties(D2D1::Point2F(), D2D1::Point2F(), 1, 1),
                                                  coll.Get(), &blobs_[i]);
            }
            blobGen_ = Gfx::Get().Generation();
        }
        for (int i = 0; i < 3; ++i) {
            if (!blobs_[i]) continue;
            const float cx = r.left + rw * (0.5f + 0.45f * std::sin(t * (0.13f + i * 0.05f) + i * 2.1f));
            const float cy = r.top + rh * (0.5f + 0.35f * std::sin(t * (0.31f + i * 0.07f) + i));
            blobs_[i]->SetCenter(D2D1::Point2F(cx, cy));
            blobs_[i]->SetRadiusX(rw * 0.32f);
            blobs_[i]->SetRadiusY(rh * 1.3f);
            dc->FillRectangle(r, blobs_[i].Get());
        }
    } else { // ASCII fire
        for (int s = 0; s < steps; ++s) {
            for (int x = 0; x < cols; ++x) state_[static_cast<size_t>(rows) * cols + x] = 0.55f + Rand01(rng_) * 0.45f;
            for (int y = 0; y < rows; ++y)
                for (int x = 0; x < cols; ++x) {
                    const size_t below = static_cast<size_t>(y + 1) * cols;
                    const float a = state_[below + x], b = state_[below + std::max(0, x - 1)], c = state_[below + std::min(cols - 1, x + 1)];
                    state_[static_cast<size_t>(y) * cols + x] = std::max(0.0f, (a * 2 + b + c) / 4 - (0.08f + Rand01(rng_) * 0.16f) * 4.0f / rows);
                }
        }
        std::vector<std::wstring> red(rows, std::wstring(cols, L' ')), orange = red, yellow = red;
        for (int y = 0; y < rows; ++y)
            for (int x = 0; x < cols; ++x) {
                const float v = state_[static_cast<size_t>(y) * cols + x];
                const int idx = mc::Clamp(static_cast<int>(v * 8), 0, 7);
                if (!idx) continue;
                (v > 0.75f ? yellow : v > 0.45f ? orange : red)[y][x] = kFire[idx];
            }
        drawLayer(red, Rgba(255, 70, 30, 0.8f));
        drawLayer(orange, Rgba(255, 150, 40, 0.9f));
        drawLayer(yellow, Rgba(255, 232, 140, 0.95f));
    }
}

} // namespace dockbg
