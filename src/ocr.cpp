#include "ocr.h"
#include "crash.h"

#include "winrt.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <thread>

namespace ocr {
namespace {

using rt::Call;
using rt::Obj;

const IID kOcrEngineStatics = {0x5BFFA85A, 0x3384, 0x3540, {0x99, 0x40, 0x69, 0x91, 0x20, 0xD4, 0x28, 0xA8}};
const IID kSoftwareBitmapStatics = {0xDF0385DB, 0x672F, 0x4A9D, {0x80, 0x6E, 0xC2, 0x44, 0x2F, 0x34, 0x3E, 0x86}};
const IID kIBuffer = {0x905A0FE0, 0xBC53, 0x11DF, {0x8C, 0x49, 0x00, 0x1E, 0x4F, 0xC6, 0x86, 0xDA}};
const IID kIBufferByteAccess = {0x905A0FEF, 0xBC53, 0x11DF, {0x8C, 0x49, 0x00, 0x1E, 0x4F, 0xC6, 0x86, 0xDA}};
const IID kIAgileObject = {0x94EA2B94, 0xE9CC, 0x49E0, {0xC0, 0xFF, 0xEE, 0x64, 0xCA, 0x8F, 0x5B, 0x90}};
const IID kIInspectable = {0xAF86E2E0, 0xB12D, 0x4C6A, {0x9C, 0x5A, 0xD7, 0xAA, 0x65, 0x10, 0x1E, 0x90}};

const int kBgra8 = 87; // Windows.Graphics.Imaging.BitmapPixelFormat.Bgra8

// Slots of the interfaces used (own methods start at 6).
enum : int {
    kStatics_MaxImageDimension = 6,
    kStatics_AvailableLanguages = 7,
    kStatics_TryCreateFromLanguage = 9,
    kStatics_TryCreateFromUserProfileLanguages = 10,
    kEngine_RecognizeAsync = 6,
    kResult_Lines = 6,
    kLine_Text = 7,
    kVector_GetAt = 6,
    kVector_Size = 7,
    kBitmapStatics_CreateCopyFromBuffer = 9,
};

// Windows' bitmap API takes its pixels as an IBuffer. This is the smallest one that works: it
// owns a byte array and hands out a pointer to it through IBufferByteAccess.
struct IInspectableX : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetIids(ULONG* count, IID** iids) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetRuntimeClassName(void** name) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetTrustLevel(int* level) = 0;
};
struct IBufferX : IInspectableX {
    virtual HRESULT STDMETHODCALLTYPE get_Capacity(UINT32* v) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Length(UINT32* v) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_Length(UINT32 v) = 0;
};
struct IBufferByteAccessX : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE Buffer(BYTE** value) = 0;
};

class PixelBuffer final : public IBufferX, public IBufferByteAccessX {
public:
    explicit PixelBuffer(std::vector<uint8_t> bytes) : bytes_(std::move(bytes)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (IsEqualIID(iid, IID_IUnknown) || IsEqualIID(iid, kIInspectable) || IsEqualIID(iid, kIBuffer) ||
            IsEqualIID(iid, kIAgileObject))
            *out = static_cast<IBufferX*>(this);
        else if (IsEqualIID(iid, kIBufferByteAccess))
            *out = static_cast<IBufferByteAccessX*>(this);
        else
            return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG n = --refs_;
        if (n == 0) delete this;
        return n;
    }
    HRESULT STDMETHODCALLTYPE GetIids(ULONG* count, IID** iids) override {
        if (!count || !iids) return E_POINTER;
        *iids = static_cast<IID*>(CoTaskMemAlloc(sizeof(IID)));
        if (!*iids) return E_OUTOFMEMORY;
        **iids = kIBuffer;
        *count = 1;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetRuntimeClassName(void** name) override {
        if (!name) return E_POINTER;
        *name = nullptr;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetTrustLevel(int* level) override {
        if (!level) return E_POINTER;
        *level = 0; // BaseTrust
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_Capacity(UINT32* v) override {
        if (!v) return E_POINTER;
        *v = static_cast<UINT32>(bytes_.size());
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_Length(UINT32* v) override { return get_Capacity(v); }
    HRESULT STDMETHODCALLTYPE put_Length(UINT32 v) override { return v <= bytes_.size() ? S_OK : E_INVALIDARG; }
    HRESULT STDMETHODCALLTYPE Buffer(BYTE** value) override {
        if (!value) return E_POINTER;
        *value = bytes_.data();
        return S_OK;
    }

private:
    ~PixelBuffer() = default;
    std::atomic<ULONG> refs_{1};
    std::vector<uint8_t> bytes_;
};

// The text engine for the user's languages, or the first language Windows can read.
Obj CreateEngine(const Obj& statics) {
    Obj engine;
    if (FAILED(Call<HRESULT>(statics.p, kStatics_TryCreateFromUserProfileLanguages, engine.Out()))) engine = Obj();
    if (engine) return engine;
    Obj langs;
    if (FAILED(Call<HRESULT>(statics.p, kStatics_AvailableLanguages, langs.Out())) || !langs) return engine;
    UINT32 n = 0;
    if (FAILED(Call<HRESULT>(langs.p, kVector_Size, &n)) || n == 0) return engine;
    Obj lang;
    if (FAILED(Call<HRESULT>(langs.p, kVector_GetAt, 0u, lang.Out())) || !lang) return engine;
    if (FAILED(Call<HRESULT>(statics.p, kStatics_TryCreateFromLanguage, lang.p, engine.Out()))) engine = Obj();
    return engine;
}

std::atomic<int> g_available{-1}; // -1 not checked yet, 0 no, 1 yes

} // namespace

int ScaleFor(int w, int h, int maxDim) {
    if (w <= 0 || h <= 0 || maxDim <= 0) return 0;
    const int longest = std::max(w, h);
    if (longest > maxDim) return 0;
    if (longest <= 500 && longest * 3 <= maxDim) return 3;
    if (longest <= 2000 && longest * 2 <= maxDim) return 2;
    return 1;
}

IconPixels Enlarge(const IconPixels& img, int k) {
    if (k <= 1 || img.Empty()) return img;
    IconPixels out;
    out.w = img.w * k;
    out.h = img.h * k;
    out.px.resize(static_cast<size_t>(out.w) * out.h * 4);
    const float inv = 1.0f / k;
    for (int y = 0; y < out.h; ++y) {
        const float sy = mc::Clamp((y + 0.5f) * inv - 0.5f, 0.0f, static_cast<float>(img.h - 1));
        const int y0 = static_cast<int>(sy), y1 = std::min(y0 + 1, img.h - 1);
        const float fy = sy - y0;
        const uint8_t* r0 = &img.px[static_cast<size_t>(y0) * img.w * 4];
        const uint8_t* r1 = &img.px[static_cast<size_t>(y1) * img.w * 4];
        uint8_t* d = &out.px[static_cast<size_t>(y) * out.w * 4];
        for (int x = 0; x < out.w; ++x) {
            const float sx = mc::Clamp((x + 0.5f) * inv - 0.5f, 0.0f, static_cast<float>(img.w - 1));
            const int x0 = static_cast<int>(sx), x1 = std::min(x0 + 1, img.w - 1);
            const float fx = sx - x0;
            for (int c = 0; c < 4; ++c) {
                const float top = r0[x0 * 4 + c] + (r0[x1 * 4 + c] - r0[x0 * 4 + c]) * fx;
                const float bot = r1[x0 * 4 + c] + (r1[x1 * 4 + c] - r1[x0 * 4 + c]) * fx;
                d[x * 4 + c] = static_cast<uint8_t>(std::lround(top + (bot - top) * fy));
            }
        }
    }
    return out;
}

std::wstring JoinLines(const std::vector<std::wstring>& lines) {
    std::wstring out;
    for (const auto& l : lines) {
        size_t a = l.find_first_not_of(L" \t"), b = l.find_last_not_of(L" \t");
        if (a == std::wstring::npos) continue;
        if (!out.empty()) out += L'\n';
        out += l.substr(a, b - a + 1);
    }
    return out;
}

bool Available() {
    int v = g_available.load();
    if (v >= 0) return v == 1;
    // A quick look for the engine's class; creating it fully happens in Read().
    Obj statics = rt::Factory(L"Windows.Media.Ocr.OcrEngine", kOcrEngineStatics);
    v = statics ? 1 : 0;
    g_available = v;
    return v == 1;
}

void SetAvailableForTest(bool on) { g_available = on ? 1 : 0; }

Result Read(const IconPixels& src) {
    Result r;
    if (src.Empty()) {
        r.error = mc::T(L"Tidak ada yang bisa dibaca.", L"Nothing to read.");
        return r;
    }
    Obj statics = rt::Factory(L"Windows.Media.Ocr.OcrEngine", kOcrEngineStatics);
    Obj bmpStatics = rt::Factory(L"Windows.Graphics.Imaging.SoftwareBitmap", kSoftwareBitmapStatics);
    if (!statics || !bmpStatics) {
        r.error = mc::T(L"Pengenalan teks tidak tersedia di PC ini.", L"Text recognition isn't available on this PC.");
        return r;
    }
    Obj engine = CreateEngine(statics);
    if (!engine) {
        r.error = mc::T(L"Windows belum punya bahasa pengenalan teks. Tambahkan di Settings > Time & language > Language "
                        L"(Optional features: Optical character recognition).", L"Windows has no text recognition language installed. Add one in Settings > Time & language > "
                        L"Language (Optional features: Optical character recognition).");
        return r;
    }
    UINT32 maxDim = 0;
    if (FAILED(Call<HRESULT>(statics.p, kStatics_MaxImageDimension, &maxDim)) || maxDim == 0) maxDim = 4000;
    const int k = ScaleFor(src.w, src.h, static_cast<int>(maxDim));
    if (k == 0) {
        r.error = mc::T(L"Area itu terlalu besar. Pilih yang lebih kecil.", L"That area is too large to read. Pick a smaller one.");
        return r;
    }
    IconPixels img = Enlarge(src, k);
    for (size_t i = 3; i < img.px.size(); i += 4) img.px[i] = 255; // opaque, so no colour is lost to alpha
    const int w = img.w, h = img.h;
    PixelBuffer* buf = new PixelBuffer(std::move(img.px));
    Obj bitmap;
    const HRESULT hr = Call<HRESULT>(bmpStatics.p, kBitmapStatics_CreateCopyFromBuffer, static_cast<IBufferX*>(buf), kBgra8,
                                     static_cast<INT32>(w), static_cast<INT32>(h), bitmap.Out());
    buf->Release();
    if (FAILED(hr) || !bitmap) {
        r.error = mc::T(L"Gambar tidak bisa disiapkan untuk dibaca.", L"Couldn't prepare the picture for reading.");
        return r;
    }
    Obj op;
    if (FAILED(Call<HRESULT>(engine.p, kEngine_RecognizeAsync, bitmap.p, op.Out())) || !op) {
        r.error = mc::T(L"Pengenalan teks tidak berjalan.", L"Text recognition didn't start.");
        return r;
    }
    Obj result = rt::AwaitObj(std::move(op), 10000);
    if (!result) {
        r.error = mc::T(L"Pengenalan teks terlalu lama atau gagal.", L"Text recognition took too long or failed.");
        return r;
    }
    std::vector<std::wstring> lines;
    Obj list;
    UINT32 n = 0;
    if (SUCCEEDED(Call<HRESULT>(result.p, kResult_Lines, list.Out())) && list &&
        SUCCEEDED(Call<HRESULT>(list.p, kVector_Size, &n))) {
        for (UINT32 i = 0; i < n && i < 2000; ++i) {
            Obj line;
            if (SUCCEEDED(Call<HRESULT>(list.p, kVector_GetAt, i, line.Out())) && line) lines.push_back(rt::GetString(line.p, kLine_Text));
        }
    }
    r.ok = true;
    r.text = JoinLines(lines);
    return r;
}

void ReadAsync(IconPixels img, HWND notify, UINT msg, int tag) {
    std::thread([img = std::move(img), notify, msg, tag]() {
        if (rt::Load()) rt::Get().RoInitialize(1); // multithreaded apartment
        Result* r = new Result();
        if (!crash::Guard("livetext", L"Live Text", [&] { *r = Read(img); }) && r->error.empty())
            r->error = L"Live Text hit an error on this PC, so MacClone turned it off.";
        r->tag = tag;
        if (!IsWindow(notify) || !PostMessageW(notify, msg, 0, reinterpret_cast<LPARAM>(r))) delete r;
    }).detach();
}

} // namespace ocr
