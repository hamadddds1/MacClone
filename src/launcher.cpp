#include "launcher.h"

#include <cmath>
#include <thread>

using namespace ui;

namespace {
const float kSearchW = 640.0f;
const float kFieldH = 52.0f;
const float kRowH = 42.0f;
const int kMaxResults = 8;
const float kShadow = 30.0f;
const UINT_PTR kCaretTimer = 11;
const int kIconPx = 96;

enum : int { kLField = 1, kLPrev = 2, kLNext = 3, kLRow0 = 100, kLDot0 = 900, kLGrid0 = 1000 };

// ---- quick math -------------------------------------------------------------------------------
struct Calc {
    const wchar_t* p;
    bool ok = true;
    void Skip() {
        while (*p == L' ') ++p;
    }
    double Number() {
        Skip();
        if (*p == L'(') {
            ++p;
            const double v = Expr();
            Skip();
            if (*p == L')') ++p;
            else ok = false;
            return v;
        }
        if (*p == L'-') {
            ++p;
            return -Number();
        }
        if (*p == L'+') {
            ++p;
            return Number();
        }
        std::wstring digits;
        while ((*p >= L'0' && *p <= L'9') || *p == L'.' || *p == L',') {
            digits += *p == L',' ? L'.' : *p;
            ++p;
        }
        if (digits.empty()) {
            ok = false;
            return 0;
        }
        return _wtof(digits.c_str());
    }
    double Power() {
        double v = Number();
        Skip();
        if (*p == L'^') {
            ++p;
            v = std::pow(v, Power());
        }
        return v;
    }
    double Term() {
        double v = Power();
        for (;;) {
            Skip();
            if (*p == L'*' || *p == L'x' || *p == L'\xD7') {
                ++p;
                v *= Power();
            } else if (*p == L'/' || *p == L':' || *p == L'\xF7') {
                ++p;
                const double d = Power();
                if (d == 0) ok = false;
                else v /= d;
            } else if (*p == L'%') {
                ++p;
                v /= 100.0;
            } else return v;
        }
    }
    double Expr() {
        double v = Term();
        for (;;) {
            Skip();
            if (*p == L'+') {
                ++p;
                v += Term();
            } else if (*p == L'-') {
                ++p;
                v -= Term();
            } else return v;
        }
    }
};

bool Evaluate(const std::wstring& q, std::wstring& out) {
    bool digit = false, op = false;
    for (wchar_t c : q) {
        if (c >= L'0' && c <= L'9') digit = true;
        else if (wcschr(L"+-*/^%x()\xD7\xF7:", c)) op = true;
        else if (c != L' ' && c != L'.' && c != L',') return false;
    }
    if (!digit || !op) return false;
    Calc c{q.c_str()};
    const double v = c.Expr();
    c.Skip();
    if (!c.ok || *c.p || !std::isfinite(v)) return false;
    wchar_t buf[64];
    if (std::fabs(v - std::round(v)) < 1e-9 && std::fabs(v) < 1e15) swprintf(buf, 64, L"%.0f", v);
    else swprintf(buf, 64, L"%.10g", v);
    out = buf;
    if (mc::Indonesian()) {
        for (auto& ch : out)
            if (ch == L'.') ch = L',';
    }
    return true;
}

void CopyText(HWND owner, const std::wstring& s) {
    if (!OpenClipboard(owner)) return;
    EmptyClipboard();
    const size_t bytes = (s.size() + 1) * sizeof(wchar_t);
    HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (g) {
        memcpy(GlobalLock(g), s.c_str(), bytes);
        GlobalUnlock(g);
        if (!SetClipboardData(CF_UNICODETEXT, g)) GlobalFree(g);
    }
    CloseClipboard();
}

std::wstring UrlEncode(const std::wstring& s) {
    std::string utf8;
    const int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
    utf8.resize(n);
    WideCharToMultiByte(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), utf8.data(), n, nullptr, nullptr);
    std::wstring out;
    const char* hex = "0123456789ABCDEF";
    for (unsigned char c : utf8) {
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') out += static_cast<wchar_t>(c);
        else if (c == ' ') out += L'+';
        else {
            out += L'%';
            out += static_cast<wchar_t>(hex[c >> 4]);
            out += static_cast<wchar_t>(hex[c & 15]);
        }
    }
    return out;
}

// Higher is better; 0 means no match.
int Score(const std::wstring& name, const std::wstring& q) {
    if (q.empty()) return 0;
    if (name.compare(0, q.size(), q) == 0) return 1000 - static_cast<int>(name.size());
    // Start of a word.
    for (size_t i = 1; i < name.size(); ++i)
        if ((name[i - 1] == L' ' || name[i - 1] == L'-' || name[i - 1] == L'.') && name.compare(i, q.size(), q) == 0)
            return 800 - static_cast<int>(name.size());
    const size_t pos = name.find(q);
    if (pos != std::wstring::npos) return 600 - static_cast<int>(pos) - static_cast<int>(name.size());
    // Letters in order ("vsc" -> "Visual Studio Code"), counting word starts.
    size_t j = 0;
    int bonus = 0;
    for (size_t i = 0; i < name.size() && j < q.size(); ++i)
        if (name[i] == q[j]) {
            if (i == 0 || name[i - 1] == L' ') bonus += 20;
            ++j;
        }
    if (j == q.size() && bonus >= 20 * static_cast<int>(std::min<size_t>(q.size(), 2))) return 300 + bonus - static_cast<int>(name.size());
    return 0;
}
} // namespace

bool Launcher::Create() {
    if (!CreateWindowFor(L"MacClone.Launcher", WS_EX_TOOLWINDOW | WS_EX_TOPMOST, WS_POPUP, nullptr, L"MacClone Launcher"))
        return false;
    SetCloseOnDeactivate(true);
    return true;
}

void Launcher::Reindex() {
    if (indexing_) return;
    indexing_ = true;
    HWND notify = App::Get().Hwnd();
    std::thread([this, notify] {
        SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);
        const HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        std::vector<InstalledApp> list = apps::IndexInstalledApps();
        std::sort(list.begin(), list.end(), [](const InstalledApp& a, const InstalledApp& b) { return a.lower < b.lower; });
        // The list is usable right away; icons follow.
        {
            std::lock_guard<std::mutex> lock(mu_);
            incoming_ = list;
            incomingIcons_.clear();
            listArrived_ = true;
        }
        PostMessageW(notify, WM_MC_APPINDEX, 0, 0);
        std::vector<IconPixels> icons(list.size());
        for (size_t i = 0; i < list.size(); ++i) apps::LoadIcon(list[i].icon, kIconPx, icons[i]);
        {
            std::lock_guard<std::mutex> lock(mu_);
            incomingIcons_ = std::move(icons);
            iconsArrived_ = true;
        }
        if (SUCCEEDED(co)) CoUninitialize();
        SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_END);
        PostMessageW(notify, WM_MC_APPINDEX, 1, 0);
    }).detach();
}

void Launcher::OnIndexReady() {
    std::lock_guard<std::mutex> lock(mu_);
    if (listArrived_) {
        listArrived_ = false;
        apps_ = std::move(incoming_);
        incoming_.clear();
        iconPx_.assign(apps_.size(), IconPixels());
        iconBmp_.assign(apps_.size(), nullptr);
        indexReady_ = true;
    }
    if (iconsArrived_) {
        iconsArrived_ = false;
        if (incomingIcons_.size() == apps_.size()) {
            iconPx_ = std::move(incomingIcons_);
            iconBmp_.assign(apps_.size(), nullptr);
        }
        incomingIcons_.clear();
        indexing_ = false; // also when the list was empty, so a later Reindex can run
    }
    if (IsOpen()) {
        Search();
        Repaint();
    }
}

void Launcher::Layout() {
    scale_ = App::Get().MonitorScale();
    const RECT m = App::Get().MonitorRect();
    if (grid_) {
        SetBounds(m.left, m.top, m.right - m.left, m.bottom - m.top);
        const float W = (m.right - m.left) / scale_, H = (m.bottom - m.top) / scale_;
        cols_ = mc::Clamp(static_cast<int>((W - 160) / 128), 4, 9);
        rows_ = mc::Clamp(static_cast<int>((H - 240) / 128), 3, 6);
        ClearHitRects();
    } else {
        const int w = static_cast<int>((kSearchW + 2 * kShadow) * scale_);
        const int rows = static_cast<int>(results_.size());
        const float hd = kFieldH + (rows ? rows * kRowH + 12 : 0) + 2 * kShadow;
        const int h = static_cast<int>(hd * scale_);
        const int x = m.left + ((m.right - m.left) - w) / 2;
        const int y = m.top + static_cast<int>((m.bottom - m.top) * 0.22f);
        SetBounds(x, y, w, h);
        const int s = static_cast<int>(kShadow * scale_);
        SetHitRects({RECT{s, s, w - s, h - s}});
    }
    UpdateScale();
}

void Launcher::Open(bool grid) {
    if (!indexReady_ && !indexing_) Reindex();
    grid_ = grid;
    query_.clear();
    sel_ = 0;
    page_ = 0;
    pageAnim_ = 0;
    Search();
    Layout();
    Show(true, true);
    SetForegroundWindow(hwnd_);
    SetFocus(hwnd_);
    caretOn_ = true;
    SetTimer(hwnd_, kCaretTimer, 530, nullptr);
    if (grid_) AnimateOpen(1.06f, W() / 2.0f, H() / 2.0f, 0.22f);
    else AnimateOpen(0.96f, W() / 2.0f, kShadow * scale_, 0.16f, -6.0f);
    Repaint();
}

void Launcher::Close() {
    KillTimer(hwnd_, kCaretTimer);
    if (Visible() && !Closing()) AnimateClose(grid_ ? 1.06f : 0.97f, 0.14f);
}

LRESULT Launcher::HandleMore(UINT m, WPARAM w, LPARAM l) {
    if (m == WM_TIMER && w == kCaretTimer) {
        caretOn_ = !caretOn_;
        Repaint();
        return 0;
    }
    return Surface::Handle(m, w, l);
}

void Launcher::Search() {
    results_.clear();
    sel_ = 0;
    std::wstring q = mc::ToLower(query_);
    while (!q.empty() && q.back() == L' ') q.pop_back();
    while (!q.empty() && q.front() == L' ') q.erase(0, 1);
    if (grid_) {
        page_ = 0;
        return;
    }
    if (q.empty()) return;
    std::wstring calc;
    if (App::Get().Cfg().calculator && Evaluate(q, calc)) {
        Result r;
        r.kind = Kind::Calc;
        r.title = L"= " + calc;
        r.sub = mc::T(L"Enter untuk menyalin hasilnya", L"Enter copies the result");
        r.score = 100000;
        results_.push_back(r);
    }
    std::vector<Result> hits;
    for (size_t i = 0; i < apps_.size(); ++i) {
        const int s = Score(apps_[i].lower, q);
        if (s <= 0) continue;
        Result r;
        r.kind = Kind::App;
        r.app = static_cast<int>(i);
        r.title = apps_[i].name;
        r.sub = mc::T(L"Aplikasi", L"Application");
        r.score = s;
        hits.push_back(r);
    }
    std::sort(hits.begin(), hits.end(), [](const Result& a, const Result& b) { return a.score > b.score; });
    for (auto& h : hits) {
        if (static_cast<int>(results_.size()) >= kMaxResults - 2) break;
        results_.push_back(h);
    }
    Result files;
    files.kind = Kind::Files;
    files.title = mc::T(L"Cari “", L"Search files for “") + query_ + L"”" + mc::T(L" di file", L"");
    files.sub = mc::T(L"Buka pencarian File Explorer", L"Opens File Explorer search");
    results_.push_back(files);
    Result web;
    web.kind = Kind::Web;
    web.title = mc::T(L"Cari “", L"Search the web for “") + query_ + L"”" + mc::T(L" di web", L"");
    web.sub = mc::T(L"Buka di browser", L"Opens in your browser");
    results_.push_back(web);
}

std::vector<int> Launcher::GridApps() const {
    std::vector<int> out;
    const std::wstring q = mc::ToLower(query_);
    for (size_t i = 0; i < apps_.size(); ++i)
        if (q.empty() || Score(apps_[i].lower, q) > 0) out.push_back(static_cast<int>(i));
    return out;
}

void Launcher::Activate(int index) {
    if (grid_) {
        if (index >= 0 && index < static_cast<int>(apps_.size())) {
            const std::wstring entry = apps_[index].entry;
            Close();
            apps::LaunchAsync(entry);
        }
        return;
    }
    if (index < 0 || index >= static_cast<int>(results_.size())) return;
    const Result r = results_[index];
    switch (r.kind) {
    case Kind::App: {
        const std::wstring entry = apps_[r.app].entry;
        Close();
        apps::LaunchAsync(entry);
        break;
    }
    case Kind::Calc:
        CopyText(hwnd_, r.title.substr(2));
        App::Get().Notify(mc::T(L"Disalin", L"Copied"), r.title.substr(2));
        Close();
        break;
    case Kind::Files:
        Close();
        apps::OpenAsync(L"search-ms:query=" + UrlEncode(query_) + L"&crumb=location:" + UrlEncode(L"%USERPROFILE%"));
        break;
    case Kind::Web:
        Close();
        apps::OpenAsync(L"https://www.google.com/search?q=" + UrlEncode(query_));
        break;
    }
}

void Launcher::OnClick(int id) {
    if (id >= kLGrid0) Activate(id - kLGrid0);
    else if (id >= kLDot0) {
        page_ = id - kLDot0;
        Repaint();
    } else if (id >= kLRow0) Activate(id - kLRow0);
    else if (id == kLPrev) OnWheel(1);
    else if (id == kLNext) OnWheel(-1);
    else if (id < 0 && grid_) Close(); // a click on empty space closes the grid
}

void Launcher::OnHover(int id) {
    if (!grid_ && id >= kLRow0 && id < kLDot0) {
        sel_ = id - kLRow0;
        Repaint();
    }
}

bool Launcher::OnKey(WPARAM vk) {
    const bool ctrl = GetKeyState(VK_CONTROL) < 0;
    switch (vk) {
    case VK_ESCAPE:
        if (!query_.empty()) {
            query_.clear();
            Search();
            Layout();
        } else Close();
        return true;
    case VK_RETURN:
        if (grid_) {
            const auto list = GridApps();
            if (!list.empty()) Activate(list[std::min<size_t>(page_ * PageSize(), list.size() - 1)]);
        } else Activate(sel_);
        return true;
    case VK_DOWN:
        if (!results_.empty()) sel_ = (sel_ + 1) % static_cast<int>(results_.size());
        return true;
    case VK_UP:
        if (!results_.empty()) sel_ = (sel_ + static_cast<int>(results_.size()) - 1) % static_cast<int>(results_.size());
        return true;
    case VK_RIGHT:
    case VK_NEXT:
        if (grid_) OnWheel(-1);
        return grid_;
    case VK_LEFT:
    case VK_PRIOR:
        if (grid_) OnWheel(1);
        return grid_;
    case VK_BACK:
        if (ctrl) {
            while (!query_.empty() && query_.back() == L' ') query_.pop_back();
            while (!query_.empty() && query_.back() != L' ') query_.pop_back();
            Search();
            if (!grid_) Layout();
            return true;
        }
        return false;
    case 'V':
        if (ctrl && OpenClipboard(hwnd_)) {
            if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
                if (const wchar_t* t = static_cast<const wchar_t*>(GlobalLock(h))) {
                    for (const wchar_t* c = t; *c && query_.size() < 200; ++c)
                        if (*c >= 32) query_ += *c;
                    GlobalUnlock(h);
                }
            }
            CloseClipboard();
            Search();
            if (!grid_) Layout();
            return true;
        }
        return false;
    }
    return false;
}

void Launcher::OnChar(wchar_t c) {
    if (c == 8) {
        if (!query_.empty()) query_.pop_back();
    } else if (c >= 32 && c != 127 && query_.size() < 200) {
        query_ += c;
    } else {
        return;
    }
    caretOn_ = true;
    Search();
    if (!grid_) Layout();
    Repaint();
}

void Launcher::OnWheel(float notches) {
    if (!grid_) {
        if (!results_.empty()) sel_ = mc::Clamp(sel_ - static_cast<int>(notches), 0, static_cast<int>(results_.size()) - 1);
        return;
    }
    const int pages = std::max(1, (static_cast<int>(GridApps().size()) + PageSize() - 1) / PageSize());
    page_ = mc::Clamp(page_ + (notches < 0 ? 1 : -1), 0, pages - 1);
    Repaint();
}

void Launcher::DrawField(ID2D1DeviceContext* dc, const D2D1_RECT_F& r, float fontPx, bool big) {
    const auto& th = Th();
    const float gx = r.left + (big ? 18 : 10);
    const float gs = big ? 22 : 14;
    const float cy = (r.top + r.bottom) / 2;
    GSearch(dc, D2D1::RectF(gx, cy - gs / 2, gx + gs, cy + gs / 2), th.text2);
    const D2D1_RECT_F tr = D2D1::RectF(gx + gs + (big ? 12 : 8), r.top, r.right - 14, r.bottom);
    if (query_.empty()) {
        Text(dc, big ? mc::T(L"Cari app, file, atau hitung…", L"Search apps, files or do math…") : mc::T(L"Cari", L"Search"), tr,
             fontPx, th.text3);
    } else {
        Text(dc, query_, tr, fontPx, th.text);
    }
    if (caretOn_) {
        float x = tr.left + (query_.empty() ? 0 : Measure(query_ + L"​", fontPx).width);
        x = std::min(x, tr.right);
        dc->FillRectangle(D2D1::RectF(x + 1, cy - fontPx * 0.62f, x + 2.5f, cy + fontPx * 0.62f), Gfx::Get().Brush(th.accent));
    }
}

void Launcher::DrawAppIcon(ID2D1DeviceContext* dc, int app, const D2D1_RECT_F& r) {
    if (app < 0 || app >= static_cast<int>(apps_.size())) return;
    if (iconGen_ != Gfx::Get().Generation()) {
        for (auto& b : iconBmp_) b.Reset();
        iconGen_ = Gfx::Get().Generation();
    }
    auto& bmp = iconBmp_[app];
    // A few new bitmaps per frame at most, so opening the grid never stalls a frame.
    if (!bmp && app < static_cast<int>(iconPx_.size()) && !iconPx_[app].Empty() && bitmapsThisFrame_ < 24) {
        bmp = Gfx::Get().MakeBitmap(iconPx_[app]);
        ++bitmapsThisFrame_;
    }
    if (bmp) {
        dc->DrawBitmap(bmp.Get(), r, 1.0f, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
    } else {
        // Placeholder until the icon arrives: a tile with the first letter.
        const auto& th = Th();
        FillRR(dc, r, (r.right - r.left) * 0.22f, th.dark ? Rgba(255, 255, 255, 0.14f) : Rgba(0, 0, 0, 0.08f));
        const std::wstring letter = apps_[app].name.substr(0, 1);
        Text(dc, letter, r, (r.bottom - r.top) * 0.45f, th.text2, ui::kCenter, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        if (iconBmp_.size() == apps_.size() && indexing_) Repaint(); // keep checking while icons load
    }
}

void Launcher::DrawUI(ID2D1DeviceContext* dc) {
    bitmapsThisFrame_ = 0;
    if (grid_) DrawGrid(dc);
    else DrawSearch(dc);
}

void Launcher::DrawSearch(ID2D1DeviceContext* dc) {
    const auto& th = Th();
    const D2D1_RECT_F panel = D2D1::RectF(kShadow, kShadow, Dw() - kShadow, Dh() - kShadow);
    DrawGlass(dc, cache_, panel, 18.0f, true, 0.16f);
    const D2D1_RECT_F field = D2D1::RectF(panel.left, panel.top, panel.right, panel.top + kFieldH);
    HitArea(kLField, field);
    DrawField(dc, field, 21.0f, true);
    if (results_.empty()) return;
    dc->FillRectangle(D2D1::RectF(panel.left, field.bottom, panel.right, field.bottom + 1), Gfx::Get().Brush(th.separator));
    float y = field.bottom + 6;
    for (size_t i = 0; i < results_.size(); ++i) {
        const Result& r = results_[i];
        const D2D1_RECT_F row = D2D1::RectF(panel.left + 6, y, panel.right - 6, y + kRowH);
        const int id = kLRow0 + static_cast<int>(i);
        HitArea(id, row);
        const bool on = static_cast<int>(i) == sel_;
        if (on) FillRR(dc, row, 9, th.accent);
        const D2D1_COLOR_F tc = on ? th.onAccent : th.text, sc = on ? Alpha(th.onAccent, 0.75f) : th.text3;
        const D2D1_RECT_F icon = D2D1::RectF(row.left + 8, row.top + 5, row.left + 40, row.bottom - 5);
        switch (r.kind) {
        case Kind::App: DrawAppIcon(dc, r.app, icon); break;
        case Kind::Calc: GCalc(dc, Inset(icon, 5, 5), tc); break;
        case Kind::Files: GFolderLine(dc, Inset(icon, 5, 5), tc); break;
        case Kind::Web: GGlobe(dc, Inset(icon, 5, 5), tc); break;
        }
        Text(dc, r.title, D2D1::RectF(icon.right + 12, row.top, row.right - 150, row.bottom), 14.5f, tc,
             ui::kLeft, r.kind == Kind::Calc ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL);
        Text(dc, r.sub, D2D1::RectF(row.right - 250, row.top, row.right - 12, row.bottom), 12.0f, sc, ui::kRight);
        y += kRowH;
    }
}

void Launcher::DrawGrid(ID2D1DeviceContext* dc) {
    const auto& th = Th();
    const float W = Dw(), H = Dh();
    // Blurred, darkened desktop behind the grid.
    DrawGlass(dc, cache_, D2D1::RectF(0, 0, W, H), 0, false, 0.05f);
    dc->FillRectangle(D2D1::RectF(0, 0, W, H), Gfx::Get().Brush(Rgba(0, 0, 0, th.dark ? 0.30f : 0.18f)));
    // Search field.
    const D2D1_RECT_F field = D2D1::RectF(W / 2 - 130, 48, W / 2 + 130, 80);
    FillRR(dc, field, 9, Rgba(255, 255, 255, 0.16f));
    StrokeRR(dc, field, 9, Rgba(255, 255, 255, 0.22f));
    HitArea(kLField, field);
    DrawField(dc, field, 14.0f, false);

    const auto list = GridApps();
    const int per = PageSize();
    const int pages = std::max(1, (static_cast<int>(list.size()) + per - 1) / per);
    page_ = std::min(page_, pages - 1);
    pageAnim_ = Spring(424242, static_cast<float>(page_), 16.0f, 0.9f);
    const float cellW = 128, cellH = 128;
    const float gridW = cols_ * cellW, gridH = rows_ * cellH;
    const float gx = (W - gridW) / 2, gy = 120 + std::max(0.0f, (H - 200 - gridH) / 2);
    dc->PushAxisAlignedClip(D2D1::RectF(0, gy - 10, W, gy + gridH + 10), D2D1_ANTIALIAS_MODE_ALIASED);
    const int firstPage = std::max(0, static_cast<int>(std::floor(pageAnim_)));
    for (int pg = firstPage; pg <= std::min(pages - 1, firstPage + 1); ++pg) {
        const float shift = (pg - pageAnim_) * W;
        if (std::fabs(shift) >= W) continue;
        for (int k = 0; k < per; ++k) {
            const int li = pg * per + k;
            if (li >= static_cast<int>(list.size())) break;
            const int app = list[li];
            const int c = k % cols_, r = k / cols_;
            const float x = gx + c * cellW + shift, y = gy + r * cellH;
            const D2D1_RECT_F cell = D2D1::RectF(x + 8, y + 4, x + cellW - 8, y + cellH - 4);
            const int id = kLGrid0 + app;
            const bool hot = std::fabs(shift) < 1 && HitArea(id, cell);
            const float s = 72 * (Pressed(id) ? 0.92f : 1.0f);
            const float cx = x + cellW / 2, iy = y + 14 + (72 - s) / 2;
            if (hot) FillRR(dc, cell, 16, Rgba(255, 255, 255, 0.10f));
            DrawAppIcon(dc, app, D2D1::RectF(cx - s / 2, iy, cx + s / 2, iy + s));
            Text(dc, apps_[app].name, D2D1::RectF(x + 6, y + 92, x + cellW - 6, y + 114), 12.5f, Rgba(255, 255, 255, 0.95f),
                 ui::kCenter);
        }
    }
    dc->PopAxisAlignedClip();
    if (list.empty()) {
        Text(dc, indexReady_ ? mc::T(L"Tidak ada app yang cocok", L"No matching apps") : mc::T(L"Memuat app…", L"Loading apps…"),
             D2D1::RectF(0, H / 2 - 20, W, H / 2 + 20), 16.0f, Rgba(255, 255, 255, 0.8f), ui::kCenter);
    }
    // Page dots.
    if (pages > 1) {
        const float dy = gy + gridH + 30, dx0 = W / 2 - (pages - 1) * 9.0f;
        for (int i = 0; i < pages; ++i) {
            const D2D1_RECT_F d = D2D1::RectF(dx0 + i * 18 - 7, dy - 7, dx0 + i * 18 + 7, dy + 7);
            HitArea(kLDot0 + i, d);
            FillCircle(dc, dx0 + i * 18, dy, 3.6f, Rgba(255, 255, 255, i == page_ ? 0.95f : 0.35f));
        }
    }
}
