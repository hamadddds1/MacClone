#include "player.h"

#include <algorithm>
#include <cmath>

using namespace ui;

namespace mediaui {

bool ArtImage::Update(ID2D1DeviceContext* dc) {
    const media::NowPlaying n = media::Current();
    const uint64_t dg = Gfx::Get().Generation();
    if (n.artGen == gen && dg == dev) return bmp != nullptr;
    gen = n.artGen;
    dev = dg;
    bmp.Reset();
    brush.Reset();
    const media::Art a = media::CurrentArt();
    if (a.size <= 0 || a.px.size() < static_cast<size_t>(a.size) * a.size * 4) return false;
    const D2D1_BITMAP_PROPERTIES p = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    if (FAILED(dc->CreateBitmap(D2D1::SizeU(a.size, a.size), a.px.data(), a.size * 4, p, &bmp))) return false;
    dc->CreateBitmapBrush(bmp.Get(), &brush);
    // The art's main color: an average that favors colorful pixels over gray ones.
    double r = 0, g = 0, b = 0, wsum = 0;
    for (size_t i = 0; i + 3 < a.px.size(); i += 4 * 7) {
        const double pb = a.px[i] / 255.0, pg = a.px[i + 1] / 255.0, pr = a.px[i + 2] / 255.0;
        const double mx = std::max({pr, pg, pb}), mn = std::min({pr, pg, pb});
        const double w = 0.05 + (mx - mn) * (mx - mn) * 4;
        r += pr * w;
        g += pg * w;
        b += pb * w;
        wsum += w;
    }
    if (wsum > 0) {
        float cr = static_cast<float>(r / wsum), cg = static_cast<float>(g / wsum), cb = static_cast<float>(b / wsum);
        // Lift it so it reads on dark and light glass.
        const float mx = std::max({cr, cg, cb, 0.01f});
        const float k = std::min(1.0f / mx, 1.6f);
        tint = D2D1::ColorF(std::min(1.0f, cr * k), std::min(1.0f, cg * k), std::min(1.0f, cb * k), 1.0f);
    }
    return true;
}

void DrawArt(ID2D1DeviceContext* dc, ArtImage& art, const D2D1_RECT_F& r, float radius, float alpha) {
    art.Update(dc);
    if (art.brush) {
        const float s = (r.right - r.left) / static_cast<float>(art.bmp->GetPixelSize().width);
        art.brush->SetTransform(D2D1::Matrix3x2F::Scale(s, s) * D2D1::Matrix3x2F::Translation(r.left, r.top));
        art.brush->SetInterpolationMode(D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        art.brush->SetOpacity(alpha);
        dc->FillRoundedRectangle(D2D1::RoundedRect(r, radius, radius), art.brush.Get());
        StrokeRR(dc, Inset(r, 0.5f, 0.5f), radius, Rgba(255, 255, 255, 0.10f * alpha), 1);
        return;
    }
    auto g = Gradient(dc, D2D1::Point2F(r.left, r.top), D2D1::Point2F(r.right, r.bottom), Rgba(255, 94, 120, alpha), Rgba(120, 90, 255, alpha));
    dc->FillRoundedRectangle(D2D1::RoundedRect(r, radius, radius), g.Get());
    // A music note.
    const float w = r.right - r.left, cx = (r.left + r.right) / 2, cy = (r.top + r.bottom) / 2;
    const D2D1_COLOR_F c = Rgba(255, 255, 255, 0.92f * alpha);
    FillCircle(dc, cx - w * 0.1f, cy + w * 0.16f, w * 0.1f, c);
    Line(dc, D2D1::Point2F(cx - w * 0.01f, cy + w * 0.16f), D2D1::Point2F(cx - w * 0.01f, cy - w * 0.2f), c, w * 0.05f);
    Line(dc, D2D1::Point2F(cx - w * 0.01f, cy - w * 0.2f), D2D1::Point2F(cx + w * 0.16f, cy - w * 0.13f), c, w * 0.05f);
}

bool Bars::Step(float dt, double now, bool playing, bool real) {
    std::array<float, media::kBands> target{};
    if (playing && real) {
        target = media::Levels();
    } else if (playing) {
        // No loopback device: a made-up beat, so the bars still show that music plays.
        const double beat = std::fmod(now * 2.1, 1.0);
        const float kick = static_cast<float>(std::exp(-beat * 6.0));
        for (int i = 0; i < media::kBands; ++i) {
            const float f = static_cast<float>(i) / media::kBands;
            const float wobble = 0.5f + 0.5f * static_cast<float>(std::sin(now * (3.1 + i * 0.37) + i * 1.7));
            target[i] = mc::Clamp(0.18f + 0.45f * wobble * (1.0f - 0.5f * f) + 0.4f * kick * (1.0f - f), 0, 1);
        }
    }
    bool moving = false;
    for (int i = 0; i < media::kBands; ++i) {
        const float floor = playing ? 0.08f : 0.06f;
        const float t = std::max(floor, target[i]);
        if (mc::SpringStep(v[i], vel[i], t, 34.0f, 0.62f, dt)) moving = true;
    }
    return moving || playing;
}

void DrawBars(ID2D1DeviceContext* dc, const Bars& b, const D2D1_RECT_F& r, int count, D2D1_COLOR_F c, bool mirrored) {
    const float w = r.right - r.left, h = r.bottom - r.top;
    const float step = w / count, bw = std::max(2.0f, step * 0.56f);
    for (int i = 0; i < count; ++i) {
        // Spread the bands over the bars (each bar shows one band, low to high).
        const int band = std::min(media::kBands - 1, i * media::kBands / count);
        const float v = mc::Clamp(b.v[band], 0.04f, 1.0f);
        const float bh = std::max(bw, v * h);
        const float x = r.left + i * step + (step - bw) / 2;
        const float y0 = mirrored ? (r.top + r.bottom) / 2 - bh / 2 : r.bottom - bh;
        // Taller bars glow a little brighter.
        FillRR(dc, D2D1::RectF(x, y0, x + bw, y0 + bh), bw / 2, Alpha(c, c.a * (0.55f + 0.45f * v)));
    }
}

std::wstring Clock(double s) {
    if (s < 0) s = 0;
    const int t = static_cast<int>(s);
    wchar_t buf[24];
    if (t >= 3600) swprintf(buf, 24, L"%d:%02d:%02d", t / 3600, t / 60 % 60, t % 60);
    else swprintf(buf, 24, L"%d:%02d", t / 60, t % 60);
    return buf;
}

std::wstring FriendlyApp(const std::wstring& id) {
    // Windows names the source by its app id: "Spotify.exe", "chrome", or a Store app's
    // "Microsoft.ZuneMusic_8wekyb3d8bbwe!Microsoft.ZuneMusic". Turn that into a name people know.
    std::wstring s = id;
    const size_t bang = s.find(L'!');
    if (bang != std::wstring::npos) s = s.substr(0, bang);
    const size_t us = s.find(L'_');
    if (us != std::wstring::npos && bang != std::wstring::npos) s = s.substr(0, us);
    const size_t slash = s.find_last_of(L"\\/");
    if (slash != std::wstring::npos) s = s.substr(slash + 1);
    std::wstring low = s;
    for (auto& ch : low) ch = static_cast<wchar_t>(towlower(ch));
    if (low.size() > 4 && low.compare(low.size() - 4, 4, L".exe") == 0) {
        s.resize(s.size() - 4);
        low.resize(low.size() - 4);
    }
    static const struct { const wchar_t* key; const wchar_t* name; } kKnown[] = {
        {L"spotify", L"Spotify"},       {L"chrome", L"Chrome"},         {L"msedge", L"Edge"},
        {L"firefox", L"Firefox"},       {L"brave", L"Brave"},           {L"opera", L"Opera"},
        {L"zunemusic", L"Media Player"}, {L"zunevideo", L"Movies & TV"}, {L"vlc", L"VLC"},
        {L"applemusic", L"Apple Music"}, {L"itunes", L"iTunes"},         {L"music.ui", L"Groove"},
        {L"youtube", L"YouTube Music"}, {L"deezer", L"Deezer"},          {L"tidal", L"TIDAL"},
        {L"discord", L"Discord"},       {L"foobar2000", L"foobar2000"}, {L"aimp", L"AIMP"},
        {L"musicbee", L"MusicBee"},     {L"wmplayer", L"Media Player"},  {L"potplayer", L"PotPlayer"},
    };
    for (const auto& k : kKnown)
        if (low.find(k.key) != std::wstring::npos) return k.name;
    // "Company.AppName" → "AppName"
    const size_t dot = s.find_last_of(L'.');
    if (dot != std::wstring::npos && dot + 1 < s.size()) s = s.substr(dot + 1);
    if (!s.empty()) s[0] = static_cast<wchar_t>(towupper(s[0]));
    return s;
}

} // namespace mediaui
