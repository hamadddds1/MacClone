#include "ui.h"

#include <dwrite_3.h>

#include <unordered_map>

#include <map>

namespace ui {

namespace {

Theme g_theme;
bool g_themeInit = false;

int g_accent = 0;
int g_wallAccent = -1; // 0xRRGGBB picked from the wallpaper

D2D1_COLOR_F AccentColor(int i, bool dark) {
    switch (i) {
    case 1: return dark ? Rgba(191, 90, 242) : Rgba(175, 82, 222);   // purple
    case 2: return dark ? Rgba(255, 55, 135) : Rgba(255, 45, 125);   // pink
    case 3: return dark ? Rgba(255, 69, 58) : Rgba(235, 55, 45);     // red
    case 4: return dark ? Rgba(255, 159, 10) : Rgba(245, 140, 0);    // orange
    case 5: return dark ? Rgba(240, 190, 20) : Rgba(220, 170, 0);    // yellow
    case 6: return dark ? Rgba(48, 209, 88) : Rgba(40, 180, 75);     // green
    case 7: return dark ? Rgba(152, 152, 157) : Rgba(128, 128, 133); // graphite
    case 8: {                                                         // from the wallpaper
        if (g_wallAccent < 0) return dark ? Rgba(10, 132, 255) : Rgba(0, 122, 255);
        const int r = (g_wallAccent >> 16) & 255, g = (g_wallAccent >> 8) & 255, b = g_wallAccent & 255;
        // A little lighter on dark, a little deeper on light, like the built-in ones.
        return dark ? Rgba(std::min(255, r + 12), std::min(255, g + 12), std::min(255, b + 12)) : Rgba(r * 92 / 100, g * 92 / 100, b * 92 / 100);
    }
    default: return dark ? Rgba(10, 132, 255) : Rgba(0, 122, 255);   // blue
    }
}

void BuildTheme(bool dark) {
    Theme t;
    t.dark = dark;
    if (dark) {
        t.text = Rgba(255, 255, 255, 0.95f);
        t.text2 = Rgba(255, 255, 255, 0.62f);
        t.text3 = Rgba(255, 255, 255, 0.38f);
        t.separator = Rgba(255, 255, 255, 0.12f);
        t.hover = Rgba(255, 255, 255, 0.12f);
        t.pressed = Rgba(255, 255, 255, 0.20f);
        t.accent = Rgba(10, 132, 255);
        t.control = Rgba(255, 255, 255, 0.16f);
        t.knob = Rgba(255, 255, 255, 1.0f);
        t.field = Rgba(0, 0, 0, 0.22f);
        t.danger = Rgba(255, 69, 58);
    } else {
        t.text = Rgba(0, 0, 0, 0.88f);
        t.text2 = Rgba(0, 0, 0, 0.55f);
        t.text3 = Rgba(0, 0, 0, 0.32f);
        t.separator = Rgba(0, 0, 0, 0.10f);
        t.hover = Rgba(0, 0, 0, 0.07f);
        t.pressed = Rgba(0, 0, 0, 0.13f);
        t.accent = Rgba(0, 122, 255);
        t.control = Rgba(0, 0, 0, 0.10f);
        t.knob = Rgba(255, 255, 255, 1.0f);
        t.field = Rgba(255, 255, 255, 0.55f);
        t.danger = Rgba(255, 59, 48);
    }
    t.accent = AccentColor(g_accent, dark);
    // Dark text on light accents (yellow, or a pale wallpaper color).
    const D2D1_COLOR_F a = t.accent;
    const bool light = 0.299f * a.r + 0.587f * a.g + 0.114f * a.b > 0.72f;
    t.onAccent = (g_accent == 5 || light) ? Rgba(0, 0, 0, 0.85f) : Rgba(255, 255, 255);
    g_theme = t;
    g_themeInit = true;
}

ComPtr<ID2D1StrokeStyle> g_round;

ID2D1StrokeStyle* RoundStroke() {
    if (!g_round && Gfx::Get().Factory()) {
        D2D1_STROKE_STYLE_PROPERTIES p = D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
                                                                     D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
        Gfx::Get().Factory()->CreateStrokeStyle(p, nullptr, 0, &g_round);
    }
    return g_round.Get();
}

// Draws in a 24x24 design space mapped onto box.
struct Unit {
    ID2D1DeviceContext* dc;
    D2D1_MATRIX_3X2_F old;
    Unit(ID2D1DeviceContext* d, const D2D1_RECT_F& box) : dc(d) {
        dc->GetTransform(&old);
        const float k = std::min(box.right - box.left, box.bottom - box.top) / 24.0f;
        const float ox = box.left + ((box.right - box.left) - 24 * k) / 2, oy = box.top + ((box.bottom - box.top) - 24 * k) / 2;
        dc->SetTransform(D2D1::Matrix3x2F::Scale(k, k) * D2D1::Matrix3x2F::Translation(ox, oy) * old);
    }
    ~Unit() { dc->SetTransform(old); }
};

ID2D1SolidColorBrush* B(D2D1_COLOR_F c) { return Gfx::Get().Brush(c); }

void Line(ID2D1DeviceContext* dc, float x0, float y0, float x1, float y1, D2D1_COLOR_F c, float w) {
    dc->DrawLine(D2D1::Point2F(x0, y0), D2D1::Point2F(x1, y1), B(c), w, RoundStroke());
}

// Glyph shapes are the same every frame, so they are built once and kept. A first pass runs the
// build steps into a sink that only hashes them; the real geometry is made only for a new hash.
// (D2D geometries don't depend on the GPU device, so they survive a device reset.)
class HashSink : public ID2D1GeometrySink {
public:
    uint64_t h = 1469598103934665603ull;
    void Mix(const void* p, size_t n) {
        const unsigned char* b = static_cast<const unsigned char*>(p);
        for (size_t i = 0; i < n; ++i) h = (h ^ b[i]) * 1099511628211ull;
    }
    void Tag(int t) { Mix(&t, sizeof(t)); }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void** o) override { *o = nullptr; return E_NOINTERFACE; }
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    void STDMETHODCALLTYPE SetFillMode(D2D1_FILL_MODE m) override { Tag(1); Mix(&m, sizeof(m)); }
    void STDMETHODCALLTYPE SetSegmentFlags(D2D1_PATH_SEGMENT f) override { Tag(2); Mix(&f, sizeof(f)); }
    void STDMETHODCALLTYPE BeginFigure(D2D1_POINT_2F p, D2D1_FIGURE_BEGIN b) override { Tag(3); Mix(&p, sizeof(p)); Mix(&b, sizeof(b)); }
    void STDMETHODCALLTYPE AddLines(const D2D1_POINT_2F* p, UINT32 n) override { Tag(4); Mix(p, n * sizeof(*p)); }
    void STDMETHODCALLTYPE AddBeziers(const D2D1_BEZIER_SEGMENT* p, UINT32 n) override { Tag(5); Mix(p, n * sizeof(*p)); }
    void STDMETHODCALLTYPE EndFigure(D2D1_FIGURE_END e) override { Tag(6); Mix(&e, sizeof(e)); }
    HRESULT STDMETHODCALLTYPE Close() override { return S_OK; }
    void STDMETHODCALLTYPE AddLine(D2D1_POINT_2F p) override { Tag(7); Mix(&p, sizeof(p)); }
    void STDMETHODCALLTYPE AddBezier(const D2D1_BEZIER_SEGMENT* b) override { Tag(8); Mix(b, sizeof(*b)); }
    void STDMETHODCALLTYPE AddQuadraticBezier(const D2D1_QUADRATIC_BEZIER_SEGMENT* b) override { Tag(9); Mix(b, sizeof(*b)); }
    void STDMETHODCALLTYPE AddQuadraticBeziers(const D2D1_QUADRATIC_BEZIER_SEGMENT* b, UINT32 n) override { Tag(10); Mix(b, n * sizeof(*b)); }
    void STDMETHODCALLTYPE AddArc(const D2D1_ARC_SEGMENT* a) override { Tag(11); Mix(a, sizeof(*a)); }
};

std::unordered_map<uint64_t, ComPtr<ID2D1PathGeometry>> g_geoCache;

template <typename F> ComPtr<ID2D1PathGeometry> Path(F build, bool closed = true) {
    (void)closed;
    HashSink hs;
    build(&hs);
    auto it = g_geoCache.find(hs.h);
    if (it != g_geoCache.end()) return it->second;
    ComPtr<ID2D1PathGeometry> g;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(Gfx::Get().Factory()->CreatePathGeometry(&g)) || FAILED(g->Open(&sink))) return nullptr;
    build(sink.Get());
    sink->Close();
    if (g_geoCache.size() > 1024) g_geoCache.clear(); // shapes driven by changing values (levels) stay bounded
    g_geoCache.emplace(hs.h, g);
    return g;
}

ComPtr<ID2D1PathGeometry> Poly(std::initializer_list<D2D1_POINT_2F> pts, bool closed) {
    return Path([&](ID2D1GeometrySink* s) {
        auto it = pts.begin();
        s->BeginFigure(*it, closed ? D2D1_FIGURE_BEGIN_FILLED : D2D1_FIGURE_BEGIN_HOLLOW);
        for (++it; it != pts.end(); ++it) s->AddLine(*it);
        s->EndFigure(closed ? D2D1_FIGURE_END_CLOSED : D2D1_FIGURE_END_OPEN);
    });
}

D2D1_POINT_2F P(float x, float y) { return D2D1::Point2F(x, y); }

// Adds a circular arc to the current figure as cubic Bezier pieces (at most 90 degrees each).
// Angles in degrees, 0 = right, counter-clockwise, y up; the figure must be at the a0 point.
// Beziers draw the same everywhere, including renderers that don't support arc segments.
void AddArcBez(ID2D1GeometrySink* s, float cx, float cy, float r, float a0, float a1) {
    const float k = 3.14159265f / 180.0f;
    const int n = std::max(1, static_cast<int>(std::ceil(std::fabs(a1 - a0) / 90.0f - 1e-4f)));
    const float step = (a1 - a0) / n;
    const float h = 4.0f / 3.0f * std::tan(step * k / 4.0f) * r;
    for (int i = 0; i < n; ++i) {
        const float t0 = (a0 + step * i) * k, t1 = (a0 + step * (i + 1)) * k;
        const float x0 = cx + r * std::cos(t0), y0 = cy - r * std::sin(t0);
        const float x1 = cx + r * std::cos(t1), y1 = cy - r * std::sin(t1);
        // Tangent directions (screen coordinates, y down).
        const float d0x = -std::sin(t0), d0y = -std::cos(t0);
        const float d1x = -std::sin(t1), d1y = -std::cos(t1);
        s->AddBezier(D2D1::BezierSegment(P(x0 + h * d0x, y0 + h * d0y), P(x1 - h * d1x, y1 - h * d1y), P(x1, y1)));
    }
}

// Arc centered at (cx, cy) from angle a0 to a1 (degrees, 0 = right, counter-clockwise, y up).
void Arc(ID2D1DeviceContext* dc, float cx, float cy, float r, float a0, float a1, D2D1_COLOR_F c, float w) {
    const float k = 3.14159265f / 180.0f;
    auto g = Path([&](ID2D1GeometrySink* s) {
        s->BeginFigure(P(cx + r * std::cos(a1 * k), cy - r * std::sin(a1 * k)), D2D1_FIGURE_BEGIN_HOLLOW);
        AddArcBez(s, cx, cy, r, a1, a0);
        s->EndFigure(D2D1_FIGURE_END_OPEN);
    });
    if (g) dc->DrawGeometry(g.Get(), B(c), w, RoundStroke());
}

std::wstring g_textFamily, g_displayFamily;
std::wstring g_fontChoice = L"Inter";
ComPtr<IDWriteFontCollection> g_textCollection; // null: the system collection
ComPtr<IDWriteFontCollection> g_inter;
bool g_interTried = false;

// Inter, from MacClone.exe's own resources, as a private font collection (nothing is installed).
IDWriteFontCollection* InterCollection() {
    if (g_interTried) return g_inter.Get();
    g_interTried = true;
    ComPtr<IDWriteFactory5> f5;
    if (!Gfx::Get().DWrite() || FAILED(Gfx::Get().DWrite()->QueryInterface(IID_PPV_ARGS(&f5)))) return nullptr;
    ComPtr<IDWriteInMemoryFontFileLoader> loader;
    if (FAILED(f5->CreateInMemoryFontFileLoader(&loader)) || FAILED(f5->RegisterFontFileLoader(loader.Get()))) return nullptr;
    ComPtr<IDWriteFontSetBuilder1> builder;
    if (FAILED(f5->CreateFontSetBuilder(&builder))) return nullptr;
    HMODULE self = GetModuleHandleW(nullptr);
    int added = 0;
    for (int id = 101; id <= 104; ++id) {
        HRSRC r = FindResourceW(self, MAKEINTRESOURCEW(id), MAKEINTRESOURCEW(10)); // RT_RCDATA
        HGLOBAL g = r ? LoadResource(self, r) : nullptr;
        const void* data = g ? LockResource(g) : nullptr;
        const DWORD size = r ? SizeofResource(self, r) : 0;
        if (!data || !size) continue;
        ComPtr<IDWriteFontFile> file;
        // The resource stays mapped for the life of the process, so DirectWrite can read it in place.
        if (FAILED(loader->CreateInMemoryFontFileReference(f5.Get(), data, size, nullptr, &file))) continue;
        if (SUCCEEDED(builder->AddFontFile(file.Get()))) ++added;
    }
    if (!added) return nullptr;
    ComPtr<IDWriteFontSet> set;
    ComPtr<IDWriteFontCollection1> coll;
    if (FAILED(builder->CreateFontSet(&set)) || FAILED(f5->CreateFontCollectionFromFontSet(set.Get(), &coll))) return nullptr;
    UINT32 index = 0;
    BOOL exists = FALSE;
    if (FAILED(coll->FindFamilyName(L"Inter", &index, &exists)) || !exists) return nullptr;
    g_inter = coll;
    return g_inter.Get();
}

std::wstring PickFamily(const wchar_t* preferred, const wchar_t* fallback) {
    ComPtr<IDWriteFontCollection> fonts;
    if (Gfx::Get().DWrite() && SUCCEEDED(Gfx::Get().DWrite()->GetSystemFontCollection(&fonts))) {
        UINT32 index = 0;
        BOOL exists = FALSE;
        if (SUCCEEDED(fonts->FindFamilyName(preferred, &index, &exists)) && exists) return preferred;
    }
    return fallback;
}

std::map<uint64_t, ComPtr<IDWriteTextFormat>> g_fonts;
std::map<IDWriteTextFormat*, ComPtr<IDWriteInlineObject>> g_ellipsis;

} // namespace

void ArcStroke(ID2D1DeviceContext* dc, float cx, float cy, float r, float a0, float a1, D2D1_COLOR_F c, float w) {
    if (std::fabs(a1 - a0) < 0.5f) return;
    Arc(dc, cx, cy, r, a0, a1, c, w);
}

void Line(ID2D1DeviceContext* dc, D2D1_POINT_2F a, D2D1_POINT_2F b, D2D1_COLOR_F c, float w) {
    dc->DrawLine(a, b, B(c), w, RoundStroke());
}

const Theme& Th() {
    if (!g_themeInit) BuildTheme(true);
    return g_theme;
}

void SetDark(bool dark) { BuildTheme(dark); }
void SetWallpaperAccent(int rgb) {
    if (rgb == g_wallAccent) return;
    g_wallAccent = rgb;
    if (g_accent == 8) BuildTheme(g_theme.dark);
}

void SetAccent(int accent) {
    g_accent = accent;
    BuildTheme(g_theme.dark);
}
D2D1_COLOR_F Accent(int i) { return AccentColor(i, Th().dark); }

D2D1_COLOR_F Rgba(int r, int g, int b, float a) { return D2D1::ColorF(r / 255.0f, g / 255.0f, b / 255.0f, a); }
D2D1_COLOR_F Alpha(D2D1_COLOR_F c, float a) { return D2D1::ColorF(c.r, c.g, c.b, c.a * a); }
D2D1_RECT_F Inset(const D2D1_RECT_F& r, float dx, float dy) {
    return D2D1::RectF(r.left + dx, r.top + dy, r.right - dx, r.bottom - dy);
}
bool Contains(const D2D1_RECT_F& r, float x, float y) { return x >= r.left && x < r.right && y >= r.top && y < r.bottom; }

namespace {
void ResolveFamily() {
    g_textCollection.Reset();
    std::wstring choice = g_fontChoice;
    if (!choice.empty() && choice != L"Inter") {
        // An installed family; if it was removed since, use Inter.
        if (PickFamily(choice.c_str(), L"") == choice) {
            g_textFamily = g_displayFamily = choice;
            return;
        }
        choice = L"Inter";
    }
    if (choice == L"Inter" && InterCollection()) {
        g_textFamily = g_displayFamily = L"Inter";
        g_textCollection = g_inter;
        return;
    }
    g_textFamily = PickFamily(L"Segoe UI Variable Text", L"Segoe UI");
    g_displayFamily = PickFamily(L"Segoe UI Variable Display", L"Segoe UI");
}
} // namespace

const std::wstring& FontFamily() {
    if (g_textFamily.empty()) ResolveFamily();
    return g_textFamily;
}

IDWriteFontCollection* FontCollection() {
    if (g_textFamily.empty()) ResolveFamily();
    return g_textCollection.Get();
}

bool InterAvailable() { return InterCollection() != nullptr; }

std::vector<std::wstring> SystemFontFamilies() {
    std::vector<std::wstring> out;
    ComPtr<IDWriteFontCollection> fonts;
    if (!Gfx::Get().DWrite() || FAILED(Gfx::Get().DWrite()->GetSystemFontCollection(&fonts))) return out;
    const UINT32 n = fonts->GetFontFamilyCount();
    for (UINT32 i = 0; i < n; ++i) {
        ComPtr<IDWriteFontFamily> fam;
        ComPtr<IDWriteLocalizedStrings> names;
        if (FAILED(fonts->GetFontFamily(i, &fam)) || FAILED(fam->GetFamilyNames(&names))) continue;
        UINT32 idx = 0;
        BOOL exists = FALSE;
        names->FindLocaleName(L"en-us", &idx, &exists);
        if (!exists) idx = 0;
        UINT32 len = 0;
        if (FAILED(names->GetStringLength(idx, &len))) continue;
        std::wstring name(len + 1, L'\0');
        if (FAILED(names->GetString(idx, name.data(), len + 1))) continue;
        name.resize(len);
        // Symbol and vertical (@) fonts can't show interface text.
        if (name.empty() || name[0] == L'@' || mc::ContainsI(name, L"Symbol") || mc::ContainsI(name, L"Wingdings") ||
            mc::ContainsI(name, L"Webdings") || mc::ContainsI(name, L"MDL2") || mc::ContainsI(name, L"Fluent Icons"))
            continue;
        out.push_back(std::move(name));
    }
    std::sort(out.begin(), out.end(), [](const std::wstring& a, const std::wstring& b) { return _wcsicmp(a.c_str(), b.c_str()) < 0; });
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

IDWriteTextFormat* Font(float px, DWRITE_FONT_WEIGHT weight, bool display) {
    if (g_textFamily.empty()) ResolveFamily();
    const uint64_t key = (static_cast<uint64_t>(px * 64) << 20) | (static_cast<uint64_t>(weight) << 1) | (display ? 1 : 0);
    auto it = g_fonts.find(key);
    if (it != g_fonts.end()) return it->second.Get();
    ComPtr<IDWriteTextFormat> f;
    const std::wstring& fam = display ? g_displayFamily : g_textFamily;
    if (FAILED(Gfx::Get().DWrite()->CreateTextFormat(fam.c_str(), g_textCollection.Get(), weight, DWRITE_FONT_STYLE_NORMAL,
                                                     DWRITE_FONT_STRETCH_NORMAL, px, L"", &f)))
        return nullptr;
    f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    g_fonts[key] = f;
    return f.Get();
}

// Text layouts are kept and reused: the same text in the same style costs no allocation after
// its first frame. A new box size only resizes the kept layout (no allocation either), so text
// in moving or growing boxes (dock labels, sliding pages) doesn't fill the cache.
namespace {
struct LayoutCache {
    std::unordered_map<uint64_t, ComPtr<IDWriteTextLayout>> map;
    uint64_t gen = ~0ull;
};
LayoutCache g_layouts;

uint64_t LayoutKey(const std::wstring& s, float px, int weight, bool display, int align, int kind) {
    uint64_t k = 1469598103934665603ull;
    auto mix = [&](const void* p, size_t n) {
        const auto* b = static_cast<const uint8_t*>(p);
        for (size_t i = 0; i < n; ++i) k = (k ^ b[i]) * 1099511628211ull;
    };
    mix(s.data(), s.size() * sizeof(wchar_t));
    const int q[5] = {static_cast<int>(px * 8), weight, display, align, kind};
    mix(q, sizeof(q));
    return k;
}

IDWriteTextLayout* CachedLayout(uint64_t key, const std::wstring& s, IDWriteTextFormat* f, float w, float h, bool* fresh) {
    if (g_layouts.gen != Gfx::Get().Generation() || g_layouts.map.size() > 600) {
        g_layouts.map.clear(); // a changing text (a clock, a percentage) eventually lands here
        g_layouts.gen = Gfx::Get().Generation();
    }
    auto it = g_layouts.map.find(key);
    if (it != g_layouts.map.end()) {
        *fresh = false;
        IDWriteTextLayout* l = it->second.Get();
        if (l->GetMaxWidth() != w) l->SetMaxWidth(w);
        if (l->GetMaxHeight() != h) l->SetMaxHeight(h);
        return l;
    }
    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(Gfx::Get().DWrite()->CreateTextLayout(s.c_str(), static_cast<UINT32>(s.size()), f, w, h, &layout))) return nullptr;
    *fresh = true;
    return g_layouts.map.emplace(key, layout).first->second.Get();
}
} // namespace

void SetFontFamily(const std::wstring& family) {
    if (family == g_fontChoice && !g_textFamily.empty()) return;
    g_fontChoice = family;
    g_textFamily.clear();
    g_displayFamily.clear();
    // Formats, trimming signs and kept layouts all hold the old font.
    g_layouts.map.clear();
    g_ellipsis.clear();
    g_fonts.clear();
}

void Text(ID2D1DeviceContext* dc, const std::wstring& s, const D2D1_RECT_F& r, float px, D2D1_COLOR_F color, int align,
          DWRITE_FONT_WEIGHT weight, bool wrap, bool display) {
    if (s.empty() || r.right <= r.left) return;
    IDWriteTextFormat* f = Font(px, weight, display);
    if (!f) return;
    const float w = r.right - r.left, h = std::max(1.0f, r.bottom - r.top);
    bool fresh = false;
    IDWriteTextLayout* layout = CachedLayout(LayoutKey(s, px, weight, display, align, wrap ? 1 : 0), s, f, w, h, &fresh);
    if (!layout) return;
    if (!fresh) {
        dc->DrawTextLayout(D2D1::Point2F(r.left, r.top), layout, B(color), D2D1_DRAW_TEXT_OPTIONS_NONE);
        return;
    }
    layout->SetTextAlignment(align == kCenter ? DWRITE_TEXT_ALIGNMENT_CENTER
                                              : align == kRight ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_LEADING);
    layout->SetParagraphAlignment(wrap ? DWRITE_PARAGRAPH_ALIGNMENT_NEAR : DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    layout->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
    if (!wrap) {
        auto& sign = g_ellipsis[f];
        if (!sign) Gfx::Get().DWrite()->CreateEllipsisTrimmingSign(f, &sign);
        DWRITE_TRIMMING trim = {DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        layout->SetTrimming(&trim, sign.Get());
    }
    dc->DrawTextLayout(D2D1::Point2F(r.left, r.top), layout, B(color), D2D1_DRAW_TEXT_OPTIONS_NONE);
}

D2D1_SIZE_F Measure(const std::wstring& s, float px, DWRITE_FONT_WEIGHT weight, float maxW, bool display) {
    IDWriteTextFormat* f = Font(px, weight, display);
    if (!f || s.empty()) return D2D1::SizeF(0, px * 1.3f);
    bool fresh = false;
    IDWriteTextLayout* layout = CachedLayout(LayoutKey(s, px, weight, display, static_cast<int>(maxW < 99999 ? 1 : 0), 2), s, f, maxW, 10000.0f, &fresh);
    if (!layout) return D2D1::SizeF(0, px * 1.3f);
    if (fresh && maxW < 99999) layout->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    DWRITE_TEXT_METRICS m = {};
    layout->GetMetrics(&m);
    return D2D1::SizeF(m.widthIncludingTrailingWhitespace, m.height);
}

void FillRR(ID2D1DeviceContext* dc, const D2D1_RECT_F& r, float radius, D2D1_COLOR_F c) {
    dc->FillRoundedRectangle(D2D1::RoundedRect(r, radius, radius), B(c));
}

void StrokeRR(ID2D1DeviceContext* dc, const D2D1_RECT_F& r, float radius, D2D1_COLOR_F c, float width) {
    dc->DrawRoundedRectangle(D2D1::RoundedRect(r, radius, radius), B(c), width);
}

void FillCircle(ID2D1DeviceContext* dc, float cx, float cy, float radius, D2D1_COLOR_F c) {
    dc->FillEllipse(D2D1::Ellipse(P(cx, cy), radius, radius), B(c));
}

// Gradient brushes are made once per color pair and reused; each use only moves the end points,
// so drawing a gradient allocates nothing after the first frame.
ComPtr<ID2D1Brush> Gradient(ID2D1DeviceContext* dc, D2D1_POINT_2F a, D2D1_POINT_2F b, D2D1_COLOR_F c0, D2D1_COLOR_F c1) {
    static std::unordered_map<uint64_t, ComPtr<ID2D1Brush>> cache;
    static uint64_t gen = ~0ull;
    if (gen != Gfx::Get().Generation()) {
        cache.clear();
        gen = Gfx::Get().Generation();
    }
    uint64_t key = 1469598103934665603ull;
    const float parts[8] = {c0.r, c0.g, c0.b, c0.a, c1.r, c1.g, c1.b, c1.a};
    for (float f : parts) {
        uint32_t u;
        memcpy(&u, &f, 4);
        key = (key ^ u) * 1099511628211ull;
    }
    auto it = cache.find(key);
    if (it == cache.end()) {
        if (cache.size() > 256) cache.clear();
        ComPtr<ID2D1Brush> made;
        if (Gfx::IsWine() && (c0.a < 0.999f || c1.a < 0.999f)) {
            // Wine draws gradient stops opaque: use the average color instead (tests only).
            ComPtr<ID2D1SolidColorBrush> solid;
            dc->CreateSolidColorBrush(D2D1::ColorF((c0.r + c1.r) / 2, (c0.g + c1.g) / 2, (c0.b + c1.b) / 2, (c0.a + c1.a) / 2), &solid);
            made = solid;
        } else {
            const D2D1_GRADIENT_STOP stops[] = {{0.0f, c0}, {1.0f, c1}};
            ComPtr<ID2D1GradientStopCollection> coll;
            ComPtr<ID2D1LinearGradientBrush> lin;
            if (SUCCEEDED(dc->CreateGradientStopCollection(stops, 2, &coll)))
                dc->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(a, b), coll.Get(), &lin);
            made = lin;
        }
        it = cache.emplace(key, made).first;
    }
    ComPtr<ID2D1LinearGradientBrush> lin;
    if (it->second && SUCCEEDED(it->second.As(&lin))) {
        lin->SetStartPoint(a);
        lin->SetEndPoint(b);
    }
    return it->second;
}

// ---------------------------------------------------------------------------------------------
// Line glyphs

void GLogo(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c) {
    Unit u(dc, box);
    dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(3.5f, 3.5f, 20.5f, 20.5f), 5.5f, 5.5f), B(c), 1.9f);
    dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(7, 14.2f, 17, 17.6f), 1.7f, 1.7f), B(c));
    dc->FillEllipse(D2D1::Ellipse(P(9.2f, 9.2f), 1.6f, 1.6f), B(c));
}

void GWifi(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c, int bars) {
    Unit u(dc, box);
    const float cx = 12, cy = 18.5f;
    const D2D1_COLOR_F dim = Alpha(c, 0.3f);
    dc->FillEllipse(D2D1::Ellipse(P(cx, cy), 1.7f, 1.7f), B(bars >= 0 ? c : dim));
    const float radii[] = {5.4f, 9.4f, 13.4f};
    for (int i = 0; i < 3; ++i) Arc(dc, cx, cy, radii[i], 45, 135, bars > i ? c : dim, 2.1f);
    if (bars < 0) Line(dc, 5, 4, 19, 20, c, 2.0f);
}

void GEthernet(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c) {
    Unit u(dc, box);
    dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(9, 3, 15, 8.5f), 1.3f, 1.3f), B(c), 1.6f);
    dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(3, 15.5f, 9, 21), 1.3f, 1.3f), B(c), 1.6f);
    dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(15, 15.5f, 21, 21), 1.3f, 1.3f), B(c), 1.6f);
    Line(dc, 12, 8.5f, 12, 12, c, 1.6f);
    Line(dc, 6, 12, 18, 12, c, 1.6f);
    Line(dc, 6, 12, 6, 15.5f, c, 1.6f);
    Line(dc, 18, 12, 18, 15.5f, c, 1.6f);
}

void GBattery(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c, float level, bool charging) {
    Unit u(dc, box);
    level = std::max(0.0f, std::min(1.0f, level));
    dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(1.8f, 7, 19.6f, 17), 2.8f, 2.8f), B(Alpha(c, 0.55f)), 1.3f);
    dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(20.6f, 10.2f, 22.2f, 13.8f), 0.8f, 0.8f), B(Alpha(c, 0.55f)));
    const D2D1_COLOR_F fill = (level < 0.2f && !charging) ? Rgba(255, 69, 58) : c;
    if (level > 0.02f)
        dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(3.6f, 8.8f, 3.6f + 14.2f * level, 15.2f), 1.4f, 1.4f),
                                 B(fill));
    if (charging) {
        auto bolt = Poly({P(12.2f, 5.2f), P(7.6f, 12.6f), P(10.8f, 12.6f), P(9.8f, 18.8f), P(14.6f, 11.2f),
                          P(11.4f, 11.2f)},
                         true);
        if (bolt) {
            dc->DrawGeometry(bolt.Get(), B(Th().dark ? Rgba(0, 0, 0, 0.6f) : Rgba(255, 255, 255, 0.9f)), 1.4f, RoundStroke());
            dc->FillGeometry(bolt.Get(), B(c));
        }
    }
}

void GVolume(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c, float level, bool muted) {
    Unit u(dc, box);
    auto spk = Poly({P(2.5f, 9), P(6.5f, 9), P(11.5f, 4.8f), P(11.5f, 19.2f), P(6.5f, 15), P(2.5f, 15)}, true);
    if (spk) {
        dc->FillGeometry(spk.Get(), B(c));
        dc->DrawGeometry(spk.Get(), B(c), 1.0f, RoundStroke());
    }
    if (muted) {
        Line(dc, 15.5f, 9, 21, 15, c, 1.8f);
        Line(dc, 21, 9, 15.5f, 15, c, 1.8f);
        return;
    }
    // Each wave fades in over a short stretch of the level, so a level that glides lights them smoothly.
    const float from[3] = {0.0f, 0.30f, 0.62f}, radii[3] = {3.6f, 6.8f, 10.0f};
    for (int i = 0; i < 3; ++i) {
        const float f = std::clamp((level - from[i]) / 0.08f, 0.0f, 1.0f);
        Arc(dc, 12, 12, radii[i], -45, 45, Alpha(c, c.a * (0.3f + 0.7f * f)), 1.8f);
    }
}

void GControlCenter(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c) {
    Unit u(dc, box);
    dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(3, 4.5f, 21, 11), 3.25f, 3.25f), B(c), 1.6f);
    dc->FillEllipse(D2D1::Ellipse(P(17.6f, 7.75f), 2.1f, 2.1f), B(c));
    dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(3, 13, 21, 19.5f), 3.25f, 3.25f), B(c), 1.6f);
    dc->FillEllipse(D2D1::Ellipse(P(6.4f, 16.25f), 2.1f, 2.1f), B(c));
}

void GBluetooth(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c) {
    Unit u(dc, box);
    auto g = Poly({P(7, 7.5f), P(16.8f, 16.2f), P(12, 20.5f), P(12, 3.5f), P(16.8f, 7.8f), P(7, 16.5f)}, false);
    if (g) dc->DrawGeometry(g.Get(), B(c), 1.9f, RoundStroke());
}

void GMoon(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c) {
    Unit u(dc, box);
    // A crescent: the big circle minus the small one, built from the two arcs between where they cross.
    auto moon = Path([](ID2D1GeometrySink* s) {
        const float ax = 11.5f, ay = 12.5f, ar = 8, bx = 16.5f, by = 8, br = 7;
        const float dx = bx - ax, dy = by - ay, d = std::sqrt(dx * dx + dy * dy);
        const float along = (ar * ar - br * br + d * d) / (2 * d), half = std::sqrt(ar * ar - along * along);
        const float mx = ax + dx * along / d, my = ay + dy * along / d;
        const float p1x = mx + half * dy / d, p1y = my - half * dx / d, p2x = mx - half * dy / d, p2y = my + half * dx / d;
        const float deg = 180.0f / 3.14159265f;
        auto ang = [&](float cx, float cy, float x, float y) { return std::atan2(cy - y, x - cx) * deg; };
        float a1 = ang(ax, ay, p1x, p1y), a2 = ang(ax, ay, p2x, p2y);
        float b1 = ang(bx, by, p1x, p1y), b2 = ang(bx, by, p2x, p2y);
        // Outer edge: the long way round the big circle, away from the small one.
        const float toB = ang(ax, ay, bx, by);
        auto norm = [](float a) { while (a < 0) a += 360; while (a >= 360) a -= 360; return a; };
        float from = a1, to = a2;
        float sweep = norm(to - from); // counter-clockwise from p1 to p2
        if (norm(toB - from) < sweep) sweep -= 360; // that way passes the small circle: go the other way
        s->BeginFigure(P(p1x, p1y), D2D1_FIGURE_BEGIN_FILLED);
        AddArcBez(s, ax, ay, ar, from, from + sweep);
        // Inner edge: back along the small circle, the short way inside the big one.
        float isweep = norm(b1 - b2);
        const float toA = ang(bx, by, ax, ay);
        if (norm(toA - b2) > isweep) isweep -= 360;
        AddArcBez(s, bx, by, br, b2, b2 + isweep);
        s->EndFigure(D2D1_FIGURE_END_CLOSED);
    });
    if (moon) dc->FillGeometry(moon.Get(), B(c));
}

void GSun(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c) {
    Unit u(dc, box);
    dc->FillEllipse(D2D1::Ellipse(P(12, 12), 4.2f, 4.2f), B(c));
    for (int i = 0; i < 8; ++i) {
        const float a = i * 3.14159265f / 4;
        Line(dc, 12 + 7 * std::cos(a), 12 + 7 * std::sin(a), 12 + 9.6f * std::cos(a), 12 + 9.6f * std::sin(a), c, 1.9f);
    }
}

void GSearch(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c) {
    Unit u(dc, box);
    dc->DrawEllipse(D2D1::Ellipse(P(10.2f, 10.2f), 6.2f, 6.2f), B(c), 2.1f);
    Line(dc, 14.8f, 14.8f, 20.2f, 20.2f, c, 2.5f);
}

void GGear(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c) {
    Unit u(dc, box);
    dc->DrawEllipse(D2D1::Ellipse(P(12, 12), 5.6f, 5.6f), B(c), 3.0f);
    D2D1_MATRIX_3X2_F base;
    dc->GetTransform(&base);
    for (int i = 0; i < 8; ++i) {
        dc->SetTransform(D2D1::Matrix3x2F::Rotation(i * 45.0f, P(12, 12)) * base);
        dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(10.2f, 2.4f, 13.8f, 6.4f), 0.9f, 0.9f), B(c));
    }
    dc->SetTransform(base);
}

void GPlay(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c) {
    Unit u(dc, box);
    auto g = Poly({P(7.5f, 4.8f), P(19.5f, 12), P(7.5f, 19.2f)}, true);
    if (g) {
        dc->FillGeometry(g.Get(), B(c));
        dc->DrawGeometry(g.Get(), B(c), 1.6f, RoundStroke());
    }
}

void GPause(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c) {
    Unit u(dc, box);
    dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(6.5f, 5, 10.3f, 19), 1.2f, 1.2f), B(c));
    dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(13.7f, 5, 17.5f, 19), 1.2f, 1.2f), B(c));
}

void GNext(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c, bool back) {
    Unit u(dc, box);
    D2D1_MATRIX_3X2_F base;
    dc->GetTransform(&base);
    if (back) dc->SetTransform(D2D1::Matrix3x2F::Scale(-1, 1, P(12, 12)) * base);
    auto a = Poly({P(3.5f, 6.5f), P(11.5f, 12), P(3.5f, 17.5f)}, true);
    auto b = Poly({P(11.5f, 6.5f), P(19.5f, 12), P(11.5f, 17.5f)}, true);
    if (a) dc->FillGeometry(a.Get(), B(c));
    if (b) dc->FillGeometry(b.Get(), B(c));
    dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(19.2f, 6.5f, 21.2f, 17.5f), 0.8f, 0.8f), B(c));
    dc->SetTransform(base);
}

void GChevron(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c, int dir) {
    Unit u(dc, box);
    D2D1_MATRIX_3X2_F base;
    dc->GetTransform(&base);
    dc->SetTransform(D2D1::Matrix3x2F::Rotation(dir * 90.0f, P(12, 12)) * base);
    auto g = Poly({P(9, 5.5f), P(15.5f, 12), P(9, 18.5f)}, false);
    if (g) dc->DrawGeometry(g.Get(), B(c), 2.2f, RoundStroke());
    dc->SetTransform(base);
}

void GCheck(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c) {
    Unit u(dc, box);
    auto g = Poly({P(5, 12.5f), P(9.8f, 17.2f), P(19, 6.8f)}, false);
    if (g) dc->DrawGeometry(g.Get(), B(c), 2.4f, RoundStroke());
}

void GClose(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c) {
    Unit u(dc, box);
    Line(dc, 6.5f, 6.5f, 17.5f, 17.5f, c, 2.2f);
    Line(dc, 17.5f, 6.5f, 6.5f, 17.5f, c, 2.2f);
}

void GPlusMinus(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c, bool plus) {
    Unit u(dc, box);
    Line(dc, 5.5f, 12, 18.5f, 12, c, 2.2f);
    if (plus) Line(dc, 12, 5.5f, 12, 18.5f, c, 2.2f);
}

void GDisplay(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c) {
    Unit u(dc, box);
    dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(3, 4, 21, 16), 2.2f, 2.2f), B(c), 1.8f);
    Line(dc, 12, 16, 12, 19.5f, c, 1.8f);
    Line(dc, 8.5f, 20, 15.5f, 20, c, 1.8f);
}

void GBell(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c) {
    Unit u(dc, box);
    auto g = Path([](ID2D1GeometrySink* s) {
        s->BeginFigure(P(5.5f, 16.5f), D2D1_FIGURE_BEGIN_FILLED);
        s->AddLine(P(6.5f, 15));
        s->AddLine(P(6.5f, 10.5f));
        AddArcBez(s, 12, 10.5f, 5.5f, 180, 0);
        s->AddLine(P(17.5f, 15));
        s->AddLine(P(18.5f, 16.5f));
        s->EndFigure(D2D1_FIGURE_END_CLOSED);
    });
    if (g) dc->FillGeometry(g.Get(), B(c));
    dc->FillEllipse(D2D1::Ellipse(P(12, 19), 2, 1.8f), B(c));
}

void GShield(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c) {
    Unit u(dc, box);
    auto g = Path([](ID2D1GeometrySink* s) {
        s->BeginFigure(P(12, 3), D2D1_FIGURE_BEGIN_FILLED);
        s->AddLine(P(19.5f, 6));
        s->AddLine(P(19.5f, 11));
        s->AddBezier(D2D1::BezierSegment(P(19.5f, 16), P(16, 19.6f), P(12, 21.2f)));
        s->AddBezier(D2D1::BezierSegment(P(8, 19.6f), P(4.5f, 16), P(4.5f, 11)));
        s->AddLine(P(4.5f, 6));
        s->EndFigure(D2D1_FIGURE_END_CLOSED);
    });
    if (g) dc->FillGeometry(g.Get(), B(c));
}

void GDock(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c) {
    Unit u(dc, box);
    dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(3, 3.5f, 21, 20.5f), 3, 3), B(c), 1.7f);
    dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(6, 14.5f, 18, 18), 1.6f, 1.6f), B(c));
}

void GMenuBar(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c) {
    Unit u(dc, box);
    dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(3, 3.5f, 21, 20.5f), 3, 3), B(c), 1.7f);
    dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(4, 4.5f, 20, 8.5f), 2, 2), B(c));
}

void GPalette(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c) {
    Unit u(dc, box);
    dc->DrawEllipse(D2D1::Ellipse(P(12, 12), 8.5f, 8.5f), B(c), 1.8f);
    dc->FillEllipse(D2D1::Ellipse(P(8.5f, 9.5f), 1.6f, 1.6f), B(c));
    dc->FillEllipse(D2D1::Ellipse(P(12.5f, 7.5f), 1.6f, 1.6f), B(c));
    dc->FillEllipse(D2D1::Ellipse(P(16, 10.5f), 1.6f, 1.6f), B(c));
    dc->FillEllipse(D2D1::Ellipse(P(14, 15.5f), 2.1f, 2.1f), B(c));
}

void GInfo(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c) {
    Unit u(dc, box);
    dc->DrawEllipse(D2D1::Ellipse(P(12, 12), 8.5f, 8.5f), B(c), 1.8f);
    dc->FillEllipse(D2D1::Ellipse(P(12, 8), 1.3f, 1.3f), B(c));
    Line(dc, 12, 11.2f, 12, 16.5f, c, 2.0f);
}

void GWindows(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c) {
    Unit u(dc, box);
    dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(3, 7.5f, 16, 19.5f), 2, 2), B(c), 1.7f);
    dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(8, 3.5f, 21, 15.5f), 2, 2), B(c), 1.7f);
}

void GPower(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c) {
    Unit u(dc, box);
    Arc(dc, 12, 13, 7.5f, 125, 415, c, 2.0f);
    Line(dc, 12, 3.5f, 12, 11.5f, c, 2.0f);
}

void GDownload(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c) {
    Unit u(dc, box);
    Line(dc, 12, 4, 12, 15, c, 2.2f);
    auto g = Poly({P(7, 10.5f), P(12, 15.5f), P(17, 10.5f)}, false);
    if (g) dc->DrawGeometry(g.Get(), B(c), 2.2f, RoundStroke());
    Line(dc, 5, 19.5f, 19, 19.5f, c, 2.2f);
}

void GCalc(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c) {
    Unit u(dc, box);
    dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(5, 3, 19, 21), 2.5f, 2.5f), B(c), 1.7f);
    dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(7.5f, 5.5f, 16.5f, 9), 1, 1), B(c));
    for (int r = 0; r < 3; ++r)
        for (int k = 0; k < 3; ++k) dc->FillEllipse(D2D1::Ellipse(P(8.5f + k * 3.5f, 12 + r * 3.2f), 1.1f, 1.1f), B(c));
}

void GGlobe(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c) {
    Unit u(dc, box);
    dc->DrawEllipse(D2D1::Ellipse(P(12, 12), 8.5f, 8.5f), B(c), 1.7f);
    dc->DrawEllipse(D2D1::Ellipse(P(12, 12), 3.8f, 8.5f), B(c), 1.5f);
    Line(dc, 3.5f, 12, 20.5f, 12, c, 1.5f);
}

void GFolderLine(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c) {
    Unit u(dc, box);
    auto g = Poly({P(3, 6.5f), P(9, 6.5f), P(11, 8.5f), P(21, 8.5f), P(21, 19), P(3, 19)}, true);
    if (g) dc->DrawGeometry(g.Get(), B(c), 1.7f, RoundStroke());
}

// ---------------------------------------------------------------------------------------------
// Full-color icons

namespace {
float Rad(const D2D1_RECT_F& r) { return (r.right - r.left) * 0.2237f; }
} // namespace

void Badge(ID2D1DeviceContext* dc, const D2D1_RECT_F& r, D2D1_COLOR_F top, D2D1_COLOR_F bottom,
           void (*glyph)(ID2D1DeviceContext*, const D2D1_RECT_F&, D2D1_COLOR_F)) {
    const float rad = (r.right - r.left) * 0.26f;
    auto g = Gradient(dc, P(0, r.top), P(0, r.bottom), top, bottom);
    if (g) dc->FillRoundedRectangle(D2D1::RoundedRect(r, rad, rad), g.Get());
    const float in = (r.right - r.left) * 0.18f;
    if (glyph) glyph(dc, Inset(r, in, in), Rgba(255, 255, 255));
}

void IconApps(ID2D1DeviceContext* dc, const D2D1_RECT_F& r) {
    const float w = r.right - r.left, rad = Rad(r);
    auto g = Gradient(dc, P(r.left, r.top), P(r.right, r.bottom), Rgba(140, 120, 255), Rgba(62, 92, 236));
    if (g) dc->FillRoundedRectangle(D2D1::RoundedRect(r, rad, rad), g.Get());
    auto sheen = Gradient(dc, P(0, r.top), P(0, r.top + w * 0.5f), Rgba(255, 255, 255, 0.28f), Rgba(255, 255, 255, 0));
    if (sheen) dc->FillRoundedRectangle(D2D1::RoundedRect(r, rad, rad), sheen.Get());
    const float pad = w * 0.22f, cell = (w - 2 * pad) / 3, dot = cell * 0.62f;
    const D2D1_COLOR_F colors[] = {Rgba(255, 255, 255, 0.98f), Rgba(255, 255, 255, 0.86f), Rgba(255, 255, 255, 0.74f)};
    for (int y = 0; y < 3; ++y)
        for (int x = 0; x < 3; ++x) {
            const float cx = r.left + pad + cell * (x + 0.5f), cy = r.top + pad + cell * (y + 0.5f);
            dc->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(cx - dot / 2, cy - dot / 2, cx + dot / 2, cy + dot / 2), dot * 0.3f, dot * 0.3f),
                B(colors[(x + y) % 3]));
        }
}

void SoftGlow(ID2D1DeviceContext* dc, float cx, float cy, float rx, float ry, D2D1_COLOR_F c) {
    const int n = 16;
    // Each ring adds a little; together they fall off smoothly from c.a at the center to 0.
    const float a = 1.0f - std::pow(1.0f - std::min(c.a, 0.99f), 1.0f / n);
    for (int i = 0; i < n; ++i) {
        const float k = 1.0f - static_cast<float>(i) / n;
        const float e = std::sqrt(k);
        dc->FillEllipse(D2D1::Ellipse(P(cx, cy), rx * e, ry * e), B(D2D1::ColorF(c.r, c.g, c.b, a)));
    }
}

void FillHalfRounded(ID2D1DeviceContext* dc, const D2D1_RECT_F& r, float radius, ID2D1Brush* brush, bool roundTop) {
    const float rd = std::min(radius, std::min((r.right - r.left) / 2, (r.bottom - r.top)));
    auto g = Path([&](ID2D1GeometrySink* s) {
        if (roundTop) {
            s->BeginFigure(P(r.left, r.bottom), D2D1_FIGURE_BEGIN_FILLED);
            s->AddLine(P(r.left, r.top + rd));
            AddArcBez(s, r.left + rd, r.top + rd, rd, 180, 90);
            s->AddLine(P(r.right - rd, r.top));
            AddArcBez(s, r.right - rd, r.top + rd, rd, 90, 0);
            s->AddLine(P(r.right, r.bottom));
        } else {
            s->BeginFigure(P(r.left, r.top), D2D1_FIGURE_BEGIN_FILLED);
            s->AddLine(P(r.right, r.top));
            s->AddLine(P(r.right, r.bottom - rd));
            AddArcBez(s, r.right - rd, r.bottom - rd, rd, 0, -90);
            s->AddLine(P(r.left + rd, r.bottom));
            AddArcBez(s, r.left + rd, r.bottom - rd, rd, -90, -180);
        }
        s->EndFigure(D2D1_FIGURE_END_CLOSED);
    });
    if (g && brush) dc->FillGeometry(g.Get(), brush);
}

void IconGenericApp(ID2D1DeviceContext* dc, const D2D1_RECT_F& r) {
    const float w = r.right - r.left, h = r.bottom - r.top;
    const D2D1_RECT_F plate = D2D1::RectF(r.left + w * 0.06f, r.top + h * 0.06f, r.right - w * 0.06f, r.bottom - h * 0.06f);
    const float rad = (plate.right - plate.left) * 0.2237f;
    auto g = Gradient(dc, P(0, plate.top), P(0, plate.bottom), Rgba(92, 100, 118), Rgba(52, 58, 72));
    if (g) dc->FillRoundedRectangle(D2D1::RoundedRect(plate, rad, rad), g.Get());
    dc->DrawRoundedRectangle(D2D1::RoundedRect(Inset(plate, 0.5f, 0.5f), rad, rad), B(Rgba(255, 255, 255, 0.14f)), 1.0f);
    // A small window: title strip and body.
    const float pw = plate.right - plate.left;
    const D2D1_RECT_F win = D2D1::RectF(plate.left + pw * 0.22f, plate.top + pw * 0.27f, plate.right - pw * 0.22f, plate.bottom - pw * 0.27f);
    const float wr = pw * 0.07f;
    dc->FillRoundedRectangle(D2D1::RoundedRect(win, wr, wr), B(Rgba(255, 255, 255, 0.92f)));
    const D2D1_RECT_F bar = D2D1::RectF(win.left, win.top, win.right, win.top + (win.bottom - win.top) * 0.26f);
    dc->FillRoundedRectangle(D2D1::RoundedRect(bar, wr, wr), B(Rgba(120, 170, 255)));
    dc->FillRectangle(D2D1::RectF(bar.left, bar.bottom - wr, bar.right, bar.bottom), B(Rgba(120, 170, 255)));
}

void IconDownloads(ID2D1DeviceContext* dc, const D2D1_RECT_F& r) {
    const float w = r.right - r.left, h = r.bottom - r.top;
    // Back of the folder with its tab.
    auto back = Path([&](ID2D1GeometrySink* s) {
        s->BeginFigure(P(r.left + w * 0.06f, r.top + h * 0.22f), D2D1_FIGURE_BEGIN_FILLED);
        s->AddLine(P(r.left + w * 0.38f, r.top + h * 0.22f));
        s->AddLine(P(r.left + w * 0.46f, r.top + h * 0.30f));
        s->AddLine(P(r.left + w * 0.94f, r.top + h * 0.30f));
        s->AddLine(P(r.left + w * 0.94f, r.top + h * 0.86f));
        s->AddLine(P(r.left + w * 0.06f, r.top + h * 0.86f));
        s->EndFigure(D2D1_FIGURE_END_CLOSED);
    });
    auto gb = Gradient(dc, P(0, r.top), P(0, r.bottom), Rgba(120, 190, 255), Rgba(60, 140, 235));
    if (back && gb) dc->FillGeometry(back.Get(), gb.Get());
    const D2D1_RECT_F front = D2D1::RectF(r.left + w * 0.04f, r.top + h * 0.36f, r.right - w * 0.04f, r.top + h * 0.88f);
    auto gf = Gradient(dc, P(0, front.top), P(0, front.bottom), Rgba(110, 196, 255), Rgba(28, 126, 240));
    if (gf) dc->FillRoundedRectangle(D2D1::RoundedRect(front, w * 0.07f, w * 0.07f), gf.Get());
    dc->DrawLine(P(front.left + w * 0.04f, front.top + 1), P(front.right - w * 0.04f, front.top + 1),
                 B(Rgba(255, 255, 255, 0.45f)), std::max(1.0f, w * 0.015f));
    const float gs = w * 0.36f;
    const float cx = (front.left + front.right) / 2, cy = (front.top + front.bottom) / 2;
    GDownload(dc, D2D1::RectF(cx - gs / 2, cy - gs / 2, cx + gs / 2, cy + gs / 2), Rgba(255, 255, 255, 0.95f));
}

void IconTrash(ID2D1DeviceContext* dc, const D2D1_RECT_F& r, bool full) {
    const float w = r.right - r.left, h = r.bottom - r.top;
    const float top = r.top + h * 0.16f, bottom = r.bottom - h * 0.04f;
    const float l0 = r.left + w * 0.16f, r0 = r.right - w * 0.16f, l1 = r.left + w * 0.24f, r1 = r.right - w * 0.24f;
    if (full) {
        // Crumpled paper peeking out of the bin.
        D2D1_COLOR_F paper = Rgba(250, 250, 252);
        dc->FillEllipse(D2D1::Ellipse(P(r.left + w * 0.36f, top + h * 0.02f), w * 0.13f, h * 0.11f), B(paper));
        dc->FillEllipse(D2D1::Ellipse(P(r.left + w * 0.58f, top - h * 0.03f), w * 0.15f, h * 0.12f), B(Rgba(235, 238, 245)));
        dc->FillEllipse(D2D1::Ellipse(P(r.left + w * 0.66f, top + h * 0.05f), w * 0.11f, h * 0.09f), B(paper));
    }
    auto body = Poly({P(l0, top), P(r0, top), P(r1, bottom), P(l1, bottom)}, true);
    auto g = Gradient(dc, P(r.left, 0), P(r.right, 0), Rgba(205, 210, 220, 0.92f), Rgba(150, 156, 170, 0.92f));
    if (body && g) dc->FillGeometry(body.Get(), g.Get());
    auto sheen = Gradient(dc, P(l0, 0), P(r.left + w * 0.5f, 0), Rgba(255, 255, 255, 0.55f), Rgba(255, 255, 255, 0.0f));
    if (body && sheen) dc->FillGeometry(body.Get(), sheen.Get());
    for (int i = 1; i <= 4; ++i) {
        const float t = i / 5.0f;
        const float xt = l0 + (r0 - l0) * t, xb = l1 + (r1 - l1) * t;
        dc->DrawLine(P(xt, top + h * 0.06f), P(xb, bottom - h * 0.04f), B(Rgba(110, 116, 130, 0.45f)), std::max(1.0f, w * 0.018f));
    }
    if (body) dc->DrawGeometry(body.Get(), B(Rgba(120, 126, 140, 0.8f)), std::max(1.0f, w * 0.015f));
    // Rim of the bin.
    dc->FillEllipse(D2D1::Ellipse(P(r.left + w * 0.5f, top), (r0 - l0) * 0.5f, h * 0.045f), B(Rgba(120, 126, 140, 0.95f)));
    dc->DrawEllipse(D2D1::Ellipse(P(r.left + w * 0.5f, top), (r0 - l0) * 0.5f, h * 0.045f), B(Rgba(240, 242, 248, 0.9f)),
                    std::max(1.0f, w * 0.015f));
}

void IconSettings(ID2D1DeviceContext* dc, const D2D1_RECT_F& r) {
    const float w = r.right - r.left, rad = Rad(r);
    auto g = Gradient(dc, P(0, r.top), P(0, r.bottom), Rgba(176, 178, 186), Rgba(104, 106, 116));
    if (g) dc->FillRoundedRectangle(D2D1::RoundedRect(r, rad, rad), g.Get());
    const float in = w * 0.14f;
    GGear(dc, Inset(r, in, in), Rgba(52, 54, 62));
    dc->FillEllipse(D2D1::Ellipse(P((r.left + r.right) / 2, (r.top + r.bottom) / 2), w * 0.11f, w * 0.11f),
                    B(Rgba(150, 152, 160)));
}

// MacClone's own icon, drawn: the same dark tile as res/macclone.ico (tools/make_icons.py).
void IconMacClone(ID2D1DeviceContext* dc, const D2D1_RECT_F& box) {
    const float S = box.right - box.left;
    const D2D1_RECT_F r = Inset(box, S * 0.055f, S * 0.055f);
    const float rad = S * 0.225f;
    auto at = [&](float x, float y) { return P(box.left + S * x, box.top + S * y); };
    auto rect = [&](float x0, float y0, float x1, float y1) { return D2D1::RectF(box.left + S * x0, box.top + S * y0, box.left + S * x1, box.top + S * y1); };
    auto base = Gradient(dc, P(0, r.top), P(0, r.bottom), Rgba(40, 42, 52), Rgba(12, 13, 18));
    if (base) dc->FillRoundedRectangle(D2D1::RoundedRect(r, rad, rad), base.Get());
    // Glow from below: blue to violet across the lower part, fading out upward. Only plain
    // gradients inside the tile's own shape, so nothing can spill past its corners.
    // Shapes that all rest on the tile's bottom edge and reach higher and higher: the color
    // stacks up near the bottom and fades smoothly upward, never past the tile's corners.
    const int n = 24;
    auto hue = Gradient(dc, P(r.left, 0), P(r.right, 0), Rgba(50, 120, 255, 0.075f), Rgba(170, 80, 255, 0.07f));
    for (int i = 0; i < n && hue; ++i) {
        const float k = 1.0f - static_cast<float>(i) / n;
        const D2D1_RECT_F band = D2D1::RectF(r.left, r.bottom - (r.bottom - r.top) * 0.70f * k, r.right, r.bottom);
        FillHalfRounded(dc, band, rad, hue.Get(), false);
    }
    auto rim = Gradient(dc, P(0, r.top), P(0, r.bottom), Rgba(255, 255, 255, 0.30f), Rgba(255, 255, 255, 0.04f));
    if (rim) dc->DrawRoundedRectangle(D2D1::RoundedRect(Inset(r, 0.5f, 0.5f), rad, rad), rim.Get(), std::max(1.0f, S / 160));
    // Menu bar line and its dot.
    const float lw = S * 0.03f;
    dc->FillRoundedRectangle(D2D1::RoundedRect(rect(0.22f, 0.215f, 0.78f, 0.245f), lw / 2, lw / 2), B(Rgba(255, 255, 255, 0.67f)));
    dc->FillEllipse(D2D1::Ellipse(at(0.175f, 0.23f), S * 0.02f, S * 0.025f), B(Rgba(255, 255, 255, 0.9f)));
    // A frosted window.
    const D2D1_RECT_F win = rect(0.24f, 0.31f, 0.76f, 0.55f);
    dc->FillRoundedRectangle(D2D1::RoundedRect(win, S * 0.045f, S * 0.045f), B(Rgba(255, 255, 255, 0.10f)));
    dc->DrawRoundedRectangle(D2D1::RoundedRect(win, S * 0.045f, S * 0.045f), B(Rgba(255, 255, 255, 0.24f)), std::max(0.8f, S / 220));
    const D2D1_COLOR_F lights[3] = {Rgba(255, 95, 87, 0.9f), Rgba(255, 189, 46, 0.9f), Rgba(40, 200, 64, 0.9f)};
    for (int i = 0; i < 3; ++i) dc->FillEllipse(D2D1::Ellipse(at(0.295f + 0.045f * i, 0.345f), S * 0.0145f, S * 0.0145f), B(lights[i]));
    // The dock with three app tiles.
    const D2D1_RECT_F dock = rect(0.16f, 0.61f, 0.84f, 0.79f);
    dc->FillRoundedRectangle(D2D1::RoundedRect(dock, S * 0.07f, S * 0.07f), B(Rgba(255, 255, 255, 0.13f)));
    dc->DrawRoundedRectangle(D2D1::RoundedRect(dock, S * 0.07f, S * 0.07f), B(Rgba(255, 255, 255, 0.35f)), std::max(0.8f, S / 200));
    const D2D1_COLOR_F tiles[3][2] = {{Rgba(90, 160, 255), Rgba(40, 90, 235)},
                                      {Rgba(190, 120, 255), Rgba(120, 60, 230)},
                                      {Rgba(70, 230, 200), Rgba(20, 160, 160)}};
    for (int i = 0; i < 3; ++i) {
        const float cx = 0.30f + 0.20f * i, h = 0.062f;
        const D2D1_RECT_F t = rect(cx - h, 0.70f - h, cx + h, 0.70f + h);
        auto g = Gradient(dc, P(0, t.top), P(0, t.bottom), tiles[i][0], tiles[i][1]);
        if (g) dc->FillRoundedRectangle(D2D1::RoundedRect(t, S * h * 0.45f, S * h * 0.45f), g.Get());
    }
    dc->FillEllipse(D2D1::Ellipse(at(0.5f, 0.826f), S * 0.011f, S * 0.011f), B(Rgba(255, 255, 255, 0.9f)));
}

void GAppearance(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c) {
    Unit u(dc, box);
    dc->DrawEllipse(D2D1::Ellipse(P(12, 12), 8.5f, 8.5f), B(c), 1.8f);
    auto g = Path([](ID2D1GeometrySink* s) {
        s->BeginFigure(P(12, 3.5f), D2D1_FIGURE_BEGIN_FILLED);
        AddArcBez(s, 12, 12, 8.5f, 90, -90);
        s->EndFigure(D2D1_FIGURE_END_CLOSED);
    });
    if (g) dc->FillGeometry(g.Get(), B(c));
}

void GGrid(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c) {
    Unit u(dc, box);
    for (int i = 0; i < 4; ++i) {
        const float x = 4 + (i % 2) * 9, y = 4 + (i / 2) * 9;
        dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x, y, x + 7, y + 7), 1.8f, 1.8f), B(c));
    }
}

void GCorners(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c) {
    Unit u(dc, box);
    dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(3, 4, 21, 20), 2.2f, 2.2f), B(c), 1.6f);
    // Little wedges filling two corners: the pointer goes there.
    auto a = Poly({P(4.5f, 5.5f), P(10, 5.5f), P(4.5f, 11)}, true);
    auto b = Poly({P(19.5f, 18.5f), P(14, 18.5f), P(19.5f, 13)}, true);
    if (a) dc->FillGeometry(a.Get(), B(c));
    if (b) dc->FillGeometry(b.Get(), B(c));
}

void GGenie(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c) {
    Unit u(dc, box);
    // A window whose bottom narrows into a funnel ending on the dock line.
    auto g = Path([](ID2D1GeometrySink* s) {
        s->BeginFigure(P(4, 3.5f), D2D1_FIGURE_BEGIN_HOLLOW);
        s->AddLine(P(20, 3.5f));
        s->AddLine(P(20, 9));
        s->AddBezier(D2D1::BezierSegment(P(20, 13), P(15, 13.5f), P(14.5f, 17.5f)));
        s->AddLine(P(9.5f, 17.5f));
        s->AddBezier(D2D1::BezierSegment(P(9, 13.5f), P(4, 13), P(4, 9)));
        s->EndFigure(D2D1_FIGURE_END_CLOSED);
    });
    if (g) dc->DrawGeometry(g.Get(), B(c), 1.6f, RoundStroke());
    Line(dc, 4, 7, 20, 7, c, 1.4f);
    Line(dc, 5, 20.5f, 19, 20.5f, c, 2.0f);
}

void GGauge(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c) {
    Unit u(dc, box);
    Arc(dc, 12, 14, 8.5f, 200, 340, c, 2.0f);
    Line(dc, 12, 14, 16.5f, 8.5f, c, 2.0f);
    dc->FillEllipse(D2D1::Ellipse(P(12, 14), 1.9f, 1.9f), B(c));
    Line(dc, 7, 19, 17, 19, c, 1.6f);
}

void GSparkles(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c) {
    Unit u(dc, box);
    auto star = [&](float cx, float cy, float r) {
        auto g = Poly({P(cx, cy - r), P(cx + r * 0.28f, cy - r * 0.28f), P(cx + r, cy), P(cx + r * 0.28f, cy + r * 0.28f), P(cx, cy + r),
                       P(cx - r * 0.28f, cy + r * 0.28f), P(cx - r, cy), P(cx - r * 0.28f, cy - r * 0.28f)},
                      true);
        if (g) dc->FillGeometry(g.Get(), B(c));
    };
    star(10, 13, 7.5f);
    star(18.5f, 5.5f, 3.5f);
    star(18.5f, 18.5f, 2.6f);
}

// Wi-Fi with fractional bars (0..3) so the level can glide between values, and a "connecting"
// sweep: one bright arc travelling outward (sweep 0..1), as macOS does while it joins a network.
void GWifiLevel(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c, float level, float sweep, bool off) {
    Unit u(dc, box);
    const float cx = 12, cy = 18.5f;
    const D2D1_COLOR_F dim = Alpha(c, 0.3f);
    const float radii[] = {5.4f, 9.4f, 13.4f};
    if (sweep >= 0) {
        const float pos = sweep * 3.6f - 0.3f; // which arc is lit
        dc->FillEllipse(D2D1::Ellipse(P(cx, cy), 1.7f, 1.7f), B(c));
        for (int i = 0; i < 3; ++i) {
            const float d = std::fabs(pos - (i + 0.5f));
            const float a = 0.3f + 0.7f * std::max(0.0f, 1.0f - d);
            Arc(dc, cx, cy, radii[i], 45, 135, Alpha(c, c.a * a), 2.1f);
        }
        return;
    }
    dc->FillEllipse(D2D1::Ellipse(P(cx, cy), 1.7f, 1.7f), B(off ? dim : c));
    for (int i = 0; i < 3; ++i) {
        const float f = std::clamp(level - i, 0.0f, 1.0f);
        Arc(dc, cx, cy, radii[i], 45, 135, Alpha(c, c.a * (0.3f + 0.7f * f)), 2.1f);
    }
    if (off) Line(dc, 5, 4, 19, 20, c, 2.0f);
}

void GHeadphones(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c) {
    Unit u(dc, box);
    Arc(dc, 12, 13, 8.2f, 0, 180, c, 1.9f);
    dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(3.2f, 13, 7.6f, 20.5f), 1.8f, 1.8f), B(c));
    dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(16.4f, 13, 20.8f, 20.5f), 1.8f, 1.8f), B(c));
}

void GEarbuds(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c) {
    Unit u(dc, box);
    // Two earbuds: a round head with a stem, mirrored.
    dc->FillEllipse(D2D1::Ellipse(P(7, 7.5f), 3.6f, 3.6f), B(c));
    dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(7.6f, 8.5f, 10, 20), 1.2f, 1.2f), B(c));
    dc->FillEllipse(D2D1::Ellipse(P(17, 7.5f), 3.6f, 3.6f), B(c));
    dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(14, 8.5f, 16.4f, 20), 1.2f, 1.2f), B(c));
}

void GSpeakerBox(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c) {
    Unit u(dc, box);
    dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(6, 3, 18, 21), 3, 3), B(c), 1.7f);
    dc->DrawEllipse(D2D1::Ellipse(P(12, 14.5f), 3.3f, 3.3f), B(c), 1.6f);
    dc->FillEllipse(D2D1::Ellipse(P(12, 7.4f), 1.3f, 1.3f), B(c));
}

void GKeyboard(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c) {
    Unit u(dc, box);
    dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(2.5f, 6.5f, 21.5f, 17.5f), 2.4f, 2.4f), B(c), 1.6f);
    for (int r = 0; r < 2; ++r)
        for (int k = 0; k < 5; ++k) dc->FillRectangle(D2D1::RectF(5.2f + k * 3, 9.2f + r * 3, 6.8f + k * 3, 10.6f + r * 3), B(c));
    Line(dc, 8, 15, 16, 15, c, 1.4f);
}

void GMouse(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c) {
    Unit u(dc, box);
    dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(7, 3, 17, 21), 5, 5), B(c), 1.7f);
    Line(dc, 12, 6.5f, 12, 9.5f, c, 1.7f);
}

void GGamepad(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c) {
    Unit u(dc, box);
    dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(2.5f, 7, 21.5f, 18), 5.5f, 5.5f), B(c), 1.7f);
    Line(dc, 6.5f, 12.5f, 10.5f, 12.5f, c, 1.6f);
    Line(dc, 8.5f, 10.5f, 8.5f, 14.5f, c, 1.6f);
    dc->FillEllipse(D2D1::Ellipse(P(15.5f, 11.3f), 1.2f, 1.2f), B(c));
    dc->FillEllipse(D2D1::Ellipse(P(17.6f, 13.6f), 1.2f, 1.2f), B(c));
}

void GPhone(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c) {
    Unit u(dc, box);
    dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(7, 2.5f, 17, 21.5f), 2.6f, 2.6f), B(c), 1.7f);
    Line(dc, 10.5f, 5.2f, 13.5f, 5.2f, c, 1.4f);
}

void GLaptop(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c) {
    Unit u(dc, box);
    dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(4.5f, 5, 19.5f, 16), 1.6f, 1.6f), B(c), 1.7f);
    Line(dc, 2, 19, 22, 19, c, 1.9f);
}

void GAirplane(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c) {
    Unit u(dc, box);
    auto g = Poly({P(12, 2.5f), P(13.4f, 4), P(13.4f, 9.5f), P(21, 14), P(21, 16), P(13.4f, 13.5f), P(13.4f, 18.2f), P(15.8f, 20),
                   P(15.8f, 21.5f), P(12, 20.4f), P(8.2f, 21.5f), P(8.2f, 20), P(10.6f, 18.2f), P(10.6f, 13.5f), P(3, 16), P(3, 14),
                   P(10.6f, 9.5f), P(10.6f, 4)},
                  true);
    if (g) dc->FillGeometry(g.Get(), B(c));
}

void GLeaf(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c) {
    Unit u(dc, box);
    auto g = Path([](ID2D1GeometrySink* s) {
        s->BeginFigure(P(5, 19), D2D1_FIGURE_BEGIN_HOLLOW);
        s->AddBezier(D2D1::BezierSegment(P(3, 9), P(10, 4), P(20, 4)));
        s->AddBezier(D2D1::BezierSegment(P(20, 14), P(14, 20), P(5, 19)));
        s->EndFigure(D2D1_FIGURE_END_CLOSED);
    });
    if (g) dc->DrawGeometry(g.Get(), B(c), 1.7f, RoundStroke());
    Line(dc, 5, 19, 14, 10, c, 1.5f);
}

void GStage(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c) {
    Unit u(dc, box);
    dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(8.5f, 5, 21.5f, 19), 2, 2), B(c), 1.7f);
    for (int i = 0; i < 3; ++i) dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(2.5f, 5 + i * 5.2f, 6, 8.6f + i * 5.2f), 0.9f, 0.9f), B(c));
}

// The glyph for a Bluetooth device kind (bt::Kind order).
void GDeviceKind(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c, int kind) {
    switch (kind) {
    case 0: GHeadphones(dc, box, c); break;
    case 1: GSpeakerBox(dc, box, c); break;
    case 2: GKeyboard(dc, box, c); break;
    case 3: GMouse(dc, box, c); break;
    case 4: GGamepad(dc, box, c); break;
    case 5: GPhone(dc, box, c); break;
    case 6: GLaptop(dc, box, c); break;
    default: GBluetooth(dc, box, c); break;
    }
}

void GCamera(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c) {
    Unit u(dc, box);
    dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(2.5f, 7, 15.5f, 17.5f), 2.6f, 2.6f), B(c));
    auto g = Poly({P(16.5f, 11), P(21.5f, 7.8f), P(21.5f, 16.7f), P(16.5f, 13.5f)}, true);
    if (g) dc->FillGeometry(g.Get(), B(c));
}

void GMic(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c) {
    Unit u(dc, box);
    dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(9, 2.5f, 15, 14.5f), 3, 3), B(c));
    Arc(dc, 12, 11, 6.2f, 180, 360, c, 1.7f);
    Line(dc, 12, 17.2f, 12, 21, c, 1.7f);
    Line(dc, 8.8f, 21, 15.2f, 21, c, 1.7f);
}

void GMarkup(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c) {
    Unit u(dc, box);
    auto g = Poly({P(15.5f, 4.5f), P(19.5f, 8.5f), P(9, 19), P(4.5f, 19.5f), P(5, 15)}, true);
    if (g) dc->DrawGeometry(g.Get(), B(c), 1.8f, RoundStroke());
    Line(dc, 13, 7, 17, 11, c, 1.8f);
}

void GUndo(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c) {
    Unit u(dc, box);
    Arc(dc, 12.5f, 13.5f, 6.5f, -60, 160, c, 2.0f);
    auto g = Poly({P(3.6f, 8.2f), P(6.4f, 11.8f), P(10.4f, 9.8f)}, false);
    if (g) dc->DrawGeometry(g.Get(), B(c), 2.0f, RoundStroke());
}

} // namespace ui
