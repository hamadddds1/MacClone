#include "chat.h"

#include <windowsx.h>
#include <shobjidl.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <thread>

using namespace ui;
using macchat::Event;
using macchat::EventType;
using macchat::ToolKind;

namespace {
const float kWinW = 980, kWinH = 660;
const float kShadow = 30;
const float kRadius = 16;
const float kSide = 236;
const float kTitleH = 52;
const float kRowH = 30;          // an activity row
const float kIndent = 32;        // the reply's content sits right of the avatar
const UINT_PTR kCaretTimer = 31;
const UINT_PTR kCopiedTimer = 32;

enum : int {
    kIdClose = 1,
    kIdMin = 2,
    kIdNew = 3,
    kIdModel = 4,
    kIdSend = 5,
    kIdComposer = 6,
    kIdDown = 7,
    kIdRename = 8,
    kIdEffort0 = 20,
    kIdSession0 = 100,
    kIdChip0 = 1000,
    kIdChatMenu0 = 3000, // + chat: the "…" button on a chat in the list
    kIdBlock0 = 10000, // + turn * 256 + block; 250 = activity toggle, 251 = copy
};
int BlockId(size_t turn, int part) { return kIdBlock0 + static_cast<int>(turn) * 256 + part; }

const wchar_t* kChips[][2] = {
    {L"Find why my windows show square corners", L"Code"},
    {L"Explain how dock magnification works", L"Learn"},
    {L"Write a script that renames my photos by date", L"Code"},
    {L"Plan a relaxed 3-day trip to Bali", L"Plan"},
};

std::wstring Cap(const std::wstring& s) {
    if (s.empty()) return s;
    std::wstring r = s;
    r[0] = static_cast<wchar_t>(towupper(r[0]));
    return r;
}

std::wstring Seconds(double s) {
    if (s < 1) return L"less than a second";
    const int n = static_cast<int>(s + 0.5);
    if (n < 60) return std::to_wstring(n) + (n == 1 ? L" second" : L" seconds");
    const int m = n / 60, r = n % 60;
    return std::to_wstring(m) + L"m " + std::to_wstring(r) + L"s";
}

std::wstring Short(const std::wstring& s, size_t n) {
    std::wstring t;
    for (wchar_t c : s) t += (c == L'\n' || c == L'\r' || c == L'\t') ? L' ' : c;
    while (!t.empty() && t.front() == L' ') t.erase(t.begin());
    if (t.size() > n) t = t.substr(0, n - 1) + L"…";
    return t;
}

std::wstring Tokens(int n) {
    if (n < 1000) return std::to_wstring(n);
    wchar_t b[32];
    if (n >= 100000 || n % 1000 == 0) swprintf(b, 32, L"%dk", (n + 500) / 1000);
    else swprintf(b, 32, L"%.1fk", n / 1000.0);
    return b;
}

// ---- Markdown-lite ---------------------------------------------------------------------------
// Paragraphs, "- " bullets, "#" headings, ``` code blocks, **bold** and `code`. Unclosed markers
// (an answer still streaming in) run to the end, so nothing flickers when the closing one arrives.
void Inline(ChatWindow::Para& p) {
    std::wstring out;
    int boldAt = -1, codeAt = -1;
    for (size_t i = 0; i < p.text.size(); ++i) {
        const wchar_t c = p.text[i];
        if (codeAt < 0 && c == L'*' && i + 1 < p.text.size() && p.text[i + 1] == L'*') {
            if (boldAt < 0) boldAt = static_cast<int>(out.size());
            else {
                p.bold.push_back({static_cast<UINT32>(boldAt), static_cast<UINT32>(out.size() - boldAt)});
                boldAt = -1;
            }
            ++i;
            continue;
        }
        if (c == L'`') {
            if (codeAt < 0) codeAt = static_cast<int>(out.size());
            else {
                p.code.push_back({static_cast<UINT32>(codeAt), static_cast<UINT32>(out.size() - codeAt)});
                codeAt = -1;
            }
            continue;
        }
        out += c;
    }
    if (boldAt >= 0) p.bold.push_back({static_cast<UINT32>(boldAt), static_cast<UINT32>(out.size() - boldAt)});
    if (codeAt >= 0) p.code.push_back({static_cast<UINT32>(codeAt), static_cast<UINT32>(out.size() - codeAt)});
    p.text = out;
}

std::vector<ChatWindow::Para> Parse(const std::wstring& s) {
    std::vector<ChatWindow::Para> out;
    ChatWindow::Para cur;
    bool have = false, code = false;
    auto flush = [&] {
        if (have) out.push_back(std::move(cur));
        cur = ChatWindow::Para{};
        have = false;
    };
    size_t i = 0;
    for (;;) {
        size_t e = s.find(L'\n', i);
        const bool last = e == std::wstring::npos;
        if (last) e = s.size();
        std::wstring line = s.substr(i, e - i);
        if (line.compare(0, 3, L"```") == 0) {
            flush();
            if (!code) {
                cur.kind = 3;
                have = true;
            }
            code = !code;
        } else if (code) {
            if (!cur.text.empty() || have) cur.text += (cur.text.empty() && out.empty() ? L"" : (cur.text.empty() ? L"" : L"\n"));
            cur.text += line;
        } else {
            size_t f = line.find_first_not_of(L' ');
            if (f == std::wstring::npos) {
                flush();
            } else if (line.compare(f, 2, L"- ") == 0 || line.compare(f, 2, L"* ") == 0 || line.compare(f, 2, L"• ") == 0) {
                flush();
                cur.kind = 1;
                cur.text = line.substr(f + 2);
                have = true;
                flush();
            } else if (line[f] == L'#') {
                flush();
                size_t k = f;
                while (k < line.size() && line[k] == L'#') ++k;
                cur.kind = 2;
                cur.text = line.substr(std::min(line.size(), k + 1));
                have = true;
                flush();
            } else {
                if (have && cur.kind == 0) cur.text += L" " + line.substr(f);
                else {
                    flush();
                    cur.text = line.substr(f);
                    have = true;
                }
            }
        }
        if (last) break;
        i = e + 1;
    }
    flush();
    for (auto& p : out)
        if (p.kind != 3) Inline(p);
    return out;
}

// ---- Small glyphs drawn for MacChat -------------------------------------------------------------
void GTerminal(ID2D1DeviceContext* dc, const D2D1_RECT_F& b, D2D1_COLOR_F c) {
    const float w = b.right - b.left;
    StrokeRR(dc, Inset(b, w * 0.06f, w * 0.14f), w * 0.16f, c, w * 0.09f);
    Line(dc, D2D1::Point2F(b.left + w * 0.28f, b.top + w * 0.38f), D2D1::Point2F(b.left + w * 0.44f, b.top + w * 0.5f), c, w * 0.09f);
    Line(dc, D2D1::Point2F(b.left + w * 0.44f, b.top + w * 0.5f), D2D1::Point2F(b.left + w * 0.28f, b.top + w * 0.62f), c, w * 0.09f);
    Line(dc, D2D1::Point2F(b.left + w * 0.52f, b.top + w * 0.64f), D2D1::Point2F(b.left + w * 0.72f, b.top + w * 0.64f), c, w * 0.09f);
}

void GDoc(ID2D1DeviceContext* dc, const D2D1_RECT_F& b, D2D1_COLOR_F c, bool plus) {
    const float w = b.right - b.left;
    StrokeRR(dc, D2D1::RectF(b.left + w * 0.2f, b.top + w * 0.08f, b.right - w * 0.2f, b.bottom - w * 0.08f), w * 0.12f, c, w * 0.09f);
    if (plus) {
        Line(dc, D2D1::Point2F(b.left + w * 0.5f, b.top + w * 0.34f), D2D1::Point2F(b.left + w * 0.5f, b.top + w * 0.66f), c, w * 0.09f);
        Line(dc, D2D1::Point2F(b.left + w * 0.34f, b.top + w * 0.5f), D2D1::Point2F(b.left + w * 0.66f, b.top + w * 0.5f), c, w * 0.09f);
    } else {
        for (int i = 0; i < 3; ++i) {
            const float y = b.top + w * (0.34f + i * 0.16f);
            Line(dc, D2D1::Point2F(b.left + w * 0.34f, y), D2D1::Point2F(b.right - w * (i == 2 ? 0.44f : 0.34f), y), c, w * 0.08f);
        }
    }
}

void GPencil(ID2D1DeviceContext* dc, const D2D1_RECT_F& b, D2D1_COLOR_F c) {
    const float w = b.right - b.left;
    Line(dc, D2D1::Point2F(b.left + w * 0.22f, b.bottom - w * 0.22f), D2D1::Point2F(b.right - w * 0.24f, b.top + w * 0.24f), c, w * 0.2f);
    Line(dc, D2D1::Point2F(b.left + w * 0.14f, b.bottom - w * 0.12f), D2D1::Point2F(b.left + w * 0.3f, b.bottom - w * 0.12f), c, w * 0.08f);
}

void GSpark(ID2D1DeviceContext* dc, float cx, float cy, float r, D2D1_COLOR_F c) {
    // A four-pointed star.
    ComPtr<ID2D1PathGeometry> g;
    Gfx::Get().Factory()->CreatePathGeometry(&g);
    ComPtr<ID2D1GeometrySink> s;
    if (!g || FAILED(g->Open(&s))) return;
    const float k = r * 0.26f;
    s->BeginFigure(D2D1::Point2F(cx, cy - r), D2D1_FIGURE_BEGIN_FILLED);
    const D2D1_POINT_2F pts[] = {{cx + k, cy - k}, {cx + r, cy}, {cx + k, cy + k}, {cx, cy + r}, {cx - k, cy + k}, {cx - r, cy}, {cx - k, cy - k}};
    for (const auto& p : pts) s->AddLine(p);
    s->EndFigure(D2D1_FIGURE_END_CLOSED);
    s->Close();
    dc->FillGeometry(g.Get(), Gfx::Get().Brush(c));
}

void GBulb(ID2D1DeviceContext* dc, const D2D1_RECT_F& b, D2D1_COLOR_F c) {
    const float w = b.right - b.left, cx = (b.left + b.right) / 2;
    ArcStroke(dc, cx, b.top + w * 0.4f, w * 0.27f, -40, 220, c, w * 0.09f);
    Line(dc, D2D1::Point2F(cx - w * 0.13f, b.top + w * 0.72f), D2D1::Point2F(cx + w * 0.13f, b.top + w * 0.72f), c, w * 0.09f);
    Line(dc, D2D1::Point2F(cx - w * 0.08f, b.top + w * 0.86f), D2D1::Point2F(cx + w * 0.08f, b.top + w * 0.86f), c, w * 0.09f);
}

void GList(ID2D1DeviceContext* dc, const D2D1_RECT_F& b, D2D1_COLOR_F c) {
    const float w = b.right - b.left;
    for (int i = 0; i < 3; ++i) {
        const float y = b.top + w * (0.28f + i * 0.22f);
        FillCircle(dc, b.left + w * 0.22f, y, w * 0.06f, c);
        Line(dc, D2D1::Point2F(b.left + w * 0.38f, y), D2D1::Point2F(b.right - w * 0.14f, y), c, w * 0.09f);
    }
}

void GCopy(ID2D1DeviceContext* dc, const D2D1_RECT_F& b, D2D1_COLOR_F c) {
    const float w = b.right - b.left;
    StrokeRR(dc, D2D1::RectF(b.left + w * 0.32f, b.top + w * 0.1f, b.right - w * 0.1f, b.top + w * 0.68f), w * 0.12f, c, w * 0.09f);
    StrokeRR(dc, D2D1::RectF(b.left + w * 0.1f, b.top + w * 0.32f, b.left + w * 0.68f, b.bottom - w * 0.1f), w * 0.12f, c, w * 0.09f);
}

void GArrowUp(ID2D1DeviceContext* dc, float cx, float cy, float s, D2D1_COLOR_F c) {
    Line(dc, D2D1::Point2F(cx, cy + s * 0.5f), D2D1::Point2F(cx, cy - s * 0.5f), c, s * 0.2f);
    Line(dc, D2D1::Point2F(cx - s * 0.42f, cy - s * 0.08f), D2D1::Point2F(cx, cy - s * 0.5f), c, s * 0.2f);
    Line(dc, D2D1::Point2F(cx + s * 0.42f, cy - s * 0.08f), D2D1::Point2F(cx, cy - s * 0.5f), c, s * 0.2f);
}

void GCompose(ID2D1DeviceContext* dc, const D2D1_RECT_F& b, D2D1_COLOR_F c) {
    const float w = b.right - b.left;
    StrokeRR(dc, D2D1::RectF(b.left + w * 0.1f, b.top + w * 0.2f, b.right - w * 0.2f, b.bottom - w * 0.1f), w * 0.16f, c, w * 0.08f);
    Line(dc, D2D1::Point2F(b.left + w * 0.44f, b.top + w * 0.56f), D2D1::Point2F(b.right - w * 0.1f, b.top + w * 0.1f), c, w * 0.1f);
}

float g_alpha = 1.0f; // the opacity of what is being drawn (fading rows)
D2D1_COLOR_F C(D2D1_COLOR_F c) { return Alpha(c, g_alpha); }

// ---- Model marks ------------------------------------------------------------------------------
// A small round mark for each family of models, drawn here (no logo files): a colour and a simple
// shape that makes each family easy to tell apart in the chat list and next to replies.
std::wstring LowerW(std::wstring s) {
    for (auto& c : s) c = static_cast<wchar_t>(towlower(c));
    return s;
}

void FillPath(ID2D1DeviceContext* dc, const std::vector<D2D1_POINT_2F>& pts, D2D1_COLOR_F c) {
    ComPtr<ID2D1PathGeometry> g;
    Gfx::Get().Factory()->CreatePathGeometry(&g);
    ComPtr<ID2D1GeometrySink> sk;
    if (!g || FAILED(g->Open(&sk)) || pts.size() < 3) return;
    sk->BeginFigure(pts[0], D2D1_FIGURE_BEGIN_FILLED);
    for (size_t i = 1; i < pts.size(); ++i) sk->AddLine(pts[i]);
    sk->EndFigure(D2D1_FIGURE_END_CLOSED);
    sk->Close();
    dc->FillGeometry(g.Get(), Gfx::Get().Brush(c));
}

void ModelMark(ID2D1DeviceContext* dc, float cx, float cy, float r, const std::wstring& key) {
    const std::wstring k = LowerW(key);
    auto has = [&](const wchar_t* w) { return k.find(w) != std::wstring::npos; };
    const D2D1_COLOR_F white = C(Rgba(255, 255, 255));
    auto letter = [&](const wchar_t* t, D2D1_COLOR_F bg) {
        FillCircle(dc, cx, cy, r, C(bg));
        Text(dc, t, D2D1::RectF(cx - r, cy - r, cx + r, cy + r), r * 1.15f, white, kCenter, DWRITE_FONT_WEIGHT_BOLD);
    };
    if (has(L"deepseek")) {
        // Blue, with a little whale: a round body, a tail flicked up and an eye.
        FillCircle(dc, cx, cy, r, C(Rgba(77, 107, 254)));
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx - r * 0.12f, cy + r * 0.12f), r * 0.50f, r * 0.34f), Gfx::Get().Brush(white));
        FillPath(dc, {{cx + r * 0.25f, cy + r * 0.05f}, {cx + r * 0.70f, cy - r * 0.42f}, {cx + r * 0.62f, cy + r * 0.12f}, {cx + r * 0.30f, cy + r * 0.30f}}, white);
        FillCircle(dc, cx - r * 0.38f, cy + r * 0.04f, r * 0.08f, C(Rgba(77, 107, 254)));
    } else if (has(L"nemotron") || has(L"nvidia")) {
        // Green, with an eye drawn as a swirl.
        FillCircle(dc, cx, cy, r, C(Rgba(118, 185, 0)));
        ArcStroke(dc, cx, cy, r * 0.55f, 200, 520, white, r * 0.16f);
        ArcStroke(dc, cx + r * 0.05f, cy, r * 0.27f, 30, 300, white, r * 0.14f);
        FillCircle(dc, cx + r * 0.05f, cy, r * 0.09f, white);
    } else if (has(L"pickle")) {
        // Dark green, with a pickle lying on its side.
        FillCircle(dc, cx, cy, r, C(Rgba(62, 112, 46)));
        const D2D1_COLOR_F pk = C(Rgba(181, 217, 107));
        D2D1_MATRIX_3X2_F old;
        dc->GetTransform(&old);
        dc->SetTransform(D2D1::Matrix3x2F::Rotation(-35, D2D1::Point2F(cx, cy)) * old);
        FillRR(dc, D2D1::RectF(cx - r * 0.66f, cy - r * 0.30f, cx + r * 0.66f, cy + r * 0.30f), r * 0.30f, pk);
        for (int i = -1; i <= 1; ++i) FillCircle(dc, cx + i * r * 0.32f, cy + (i == 0 ? 0.08f : -0.06f) * r, r * 0.07f, C(Rgba(62, 112, 46)));
        dc->SetTransform(old);
    } else if (has(L"claude") || has(L"anthropic")) {
        FillCircle(dc, cx, cy, r, C(Rgba(217, 119, 87)));
        GSpark(dc, cx, cy, r * 0.62f, white);
    } else if (has(L"gemini") || has(L"google")) {
        auto br = Gradient(dc, D2D1::Point2F(cx - r, cy - r), D2D1::Point2F(cx + r, cy + r), C(Rgba(66, 133, 244)), C(Rgba(155, 114, 203)));
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), br.Get());
        GSpark(dc, cx, cy, r * 0.66f, white);
    } else if (has(L"gpt") || has(L"openai") || has(L"/o3") || has(L"/o4")) {
        // Dark, with a hexagon ring.
        FillCircle(dc, cx, cy, r, C(Rgba(32, 33, 35)));
        for (int i = 0; i < 6; ++i) {
            const float a0 = (60.0f * i + 30) * 3.14159265f / 180, a1 = (60.0f * (i + 1) + 30) * 3.14159265f / 180;
            Line(dc, D2D1::Point2F(cx + std::cos(a0) * r * 0.5f, cy + std::sin(a0) * r * 0.5f),
                 D2D1::Point2F(cx + std::cos(a1) * r * 0.5f, cy + std::sin(a1) * r * 0.5f), white, r * 0.14f);
        }
    } else if (has(L"kimi") || has(L"moonshot")) {
        FillCircle(dc, cx, cy, r, C(Rgba(22, 22, 26)));
        FillCircle(dc, cx - r * 0.08f, cy, r * 0.52f, white);
        FillCircle(dc, cx + r * 0.14f, cy - r * 0.12f, r * 0.46f, C(Rgba(22, 22, 26)));
    } else if (has(L"grok") || has(L"xai") || has(L"x-ai")) {
        FillCircle(dc, cx, cy, r, C(Rgba(16, 16, 18)));
        Line(dc, D2D1::Point2F(cx - r * 0.38f, cy + r * 0.42f), D2D1::Point2F(cx + r * 0.38f, cy - r * 0.42f), white, r * 0.16f);
    } else if (has(L"qwen")) {
        letter(L"Q", Rgba(97, 92, 237));
    } else if (has(L"glm") || has(L"zhipu") || has(L"z-ai")) {
        letter(L"Z", Rgba(56, 89, 255));
    } else if (has(L"mistral") || has(L"devstral") || has(L"codestral")) {
        letter(L"M", Rgba(250, 82, 15));
    } else if (has(L"llama") || has(L"meta")) {
        letter(L"L", Rgba(8, 102, 255));
    } else if (has(L"minimax")) {
        letter(L"M", Rgba(230, 60, 90));
    } else {
        // Anything else (and the demo): MacChat's own orb.
        auto br = Gradient(dc, D2D1::Point2F(cx - r, cy - r), D2D1::Point2F(cx + r, cy + r), C(Th().accent), C(Rgba(175, 82, 222)));
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), br.Get());
        GSpark(dc, cx, cy, r * 0.56f, white);
    }
}

// ---- Saving chats -----------------------------------------------------------------------------
// One UTF-8 file per chat in %APPDATA%\MacClone\chats: a line per record, fields split by tabs,
// with tabs, new lines and backslashes written as \t, \n and \\.
std::wstring Esc(const std::wstring& v) {
    std::wstring o;
    o.reserve(v.size() + 8);
    for (wchar_t c : v) {
        if (c == L'\\') o += L"\\\\";
        else if (c == L'\t') o += L"\\t";
        else if (c == L'\n') o += L"\\n";
        else if (c != L'\r') o += c;
    }
    return o;
}

std::wstring Unesc(const std::wstring& v) {
    std::wstring o;
    o.reserve(v.size());
    for (size_t i = 0; i < v.size(); ++i) {
        if (v[i] != L'\\' || i + 1 >= v.size()) {
            o += v[i];
            continue;
        }
        const wchar_t n = v[++i];
        o += n == L't' ? L'\t' : n == L'n' ? L'\n' : n;
    }
    return o;
}

std::vector<std::wstring> Fields(const std::wstring& line) {
    std::vector<std::wstring> f;
    size_t i = 0;
    for (;;) {
        const size_t j = line.find(L'\t', i);
        f.push_back(Unesc(line.substr(i, j == std::wstring::npos ? std::wstring::npos : j - i)));
        if (j == std::wstring::npos) break;
        i = j + 1;
    }
    return f;
}

uint64_t NowFileTime() {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    return (static_cast<uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
}

// Days between a FILETIME and today, counted in local calendar days (0 = today).
int DaysAgo(uint64_t ft) {
    auto localDay = [](uint64_t t) {
        FILETIME u{static_cast<DWORD>(t), static_cast<DWORD>(t >> 32)}, l;
        FileTimeToLocalFileTime(&u, &l);
        return static_cast<long long>(((static_cast<uint64_t>(l.dwHighDateTime) << 32) | l.dwLowDateTime) / 864000000000ull);
    };
    if (ft == 0) return 100000;
    return static_cast<int>(std::max(0LL, localDay(NowFileTime()) - localDay(ft)));
}

int ToInt(const std::wstring& s) { return static_cast<int>(wcstol(s.c_str(), nullptr, 10)); }
double ToNum(const std::wstring& s) { return wcstod(s.c_str(), nullptr); }

std::map<std::wstring, ComPtr<IDWriteTextLayout>> g_shimmerText;

bool IsActivity(const ChatWindow::Block& b) {
    return b.kind == ChatWindow::Block::Thinking || b.kind == ChatWindow::Block::Tool || b.kind == ChatWindow::Block::Edit ||
           b.kind == ChatWindow::Block::Todos;
}

} // namespace

// ---------------------------------------------------------------------------------------------
// Window

ChatWindow::ChatWindow() = default;

ChatWindow::~ChatWindow() {
    if (pipe_) pipe_->stop = true;
}

bool ChatWindow::Create() {
    if (!CreateWindowFor(L"MacClone.MacChat", WS_EX_APPWINDOW, WS_POPUP | WS_MINIMIZEBOX | WS_SYSMENU, nullptr, L"MacChat")) return false;
    macchat::SetBackendPath(App::Get().Cfg().chatOpencode);
    demo_ = !macchat::Configured();
    models_ = demo_ ? macchat::DemoModels() : macchat::Models();
    if (models_.empty()) {
        // Configured but no list: one unnamed model so the window still works.
        macchat::ModelInfo m;
        m.id = L"default";
        m.name = L"Default";
        models_.push_back(m);
    }
    LoadChats();
    NewChat();
    return true;
}

void ChatWindow::Open() {
    if (!Visible()) {
        scale_ = App::Get().MonitorScale();
        const RECT m = App::Get().WorkRect();
        const float ww = std::min(kWinW, (m.right - m.left) / scale_ - 2 * kShadow - 20);
        const float wh = std::min(kWinH, (m.bottom - m.top) / scale_ - 2 * kShadow - 10);
        const int w = static_cast<int>((ww + 2 * kShadow) * scale_), h = static_cast<int>((wh + 2 * kShadow) * scale_);
        SetBounds(m.left + ((m.right - m.left) - w) / 2, m.top + ((m.bottom - m.top) - h) / 2, w, h);
        UpdateScale();
        const int s = static_cast<int>(kShadow * scale_);
        SetHitRects({RECT{s, s, w - s, h - s}});
        UseGlassRegion();
        openedAt_ = Gfx::Get().FrameNow();
        emptyS_ = Sp{};
        Show(true, true);
        AnimateOpen(0.94f, w / 2.0f, h / 2.0f, 0.24f);
    } else if (IsIconic(hwnd_)) {
        ShowWindow(hwnd_, SW_RESTORE);
    }
    SetForegroundWindow(hwnd_);
    ResetCaret();
    Repaint();
}

void ChatWindow::Close() {
    KillTimer(hwnd_, kCaretTimer);
    if (Visible() && !Closing()) AnimateClose(0.96f, 0.16f);
}

void ChatWindow::NewChat() {
    // An empty chat is reused rather than piling up.
    if (!sessions_.empty() && sessions_[cur_]->turns.empty()) {
        Repaint();
        return;
    }
    auto s = std::make_unique<Session>();
    // Unique across runs too: the chat's file is named after it.
    wchar_t id[64];
    swprintf(id, 64, L"chat-%llx-%d", static_cast<unsigned long long>(NowFileTime()), ++chatCounter_);
    s->id = id;
    s->title = L"New chat";
    s->updated = NowFileTime();
    GetLocalTime(&s->when);
    s->born = Gfx::Get().FrameNow();
    if (!sessions_.empty()) {
        s->model = Cur().model;
        s->effort = Cur().effort;
    } else {
        s->model = std::min<int>(1, static_cast<int>(models_.size()) - 1);
        s->effort = models_[s->model].defaultEffort;
    }
    sessions_.insert(sessions_.begin(), std::move(s));
    cur_ = 0;
    SortChats();
    sideScrollTarget_ = 0;
    scroll_ = scrollTarget_ = 0;
    scrollS_ = Sp{};
    follow_ = true;
    emptyS_ = Sp{};
    Repaint();
}

const macchat::ModelInfo* ChatWindow::Model(const Session& s) const {
    if (models_.empty()) return nullptr;
    return &models_[std::min<size_t>(s.model, models_.size() - 1)];
}

void ChatWindow::Send(const std::wstring& raw) {
    std::wstring text = raw;
    while (!text.empty() && (text.back() == L'\n' || text.back() == L' ')) text.pop_back();
    while (!text.empty() && (text.front() == L'\n' || text.front() == L' ')) text.erase(text.begin());
    if (text.empty()) return;
    if (pipe_) StopReply();
    Session& s = Cur();
    const double now = Gfx::Get().FrameNow();
    Turn t;
    t.user = text;
    t.streaming = true;
    t.started = now;
    t.born = now;
    const macchat::ModelInfo* m = Model(s);
    t.model = m ? m->name : L"";
    t.modelKey = m ? m->id + L" " + m->name : L"";
    if (m && !m->efforts.empty()) t.effort = m->efforts[std::min<size_t>(s.effort, m->efforts.size() - 1)];
    if (s.turns.empty()) s.title = Short(text, 42);
    s.turns.push_back(std::move(t));
    s.updated = NowFileTime();
    follow_ = true;

    macchat::Request req;
    req.chatId = s.id;
    req.model = m ? m->id : L"";
    req.effort = s.turns.back().effort;
    for (const Turn& old : s.turns) {
        req.history.push_back(macchat::ChatMessage{macchat::Role::User, old.user});
        if (&old != &s.turns.back()) req.history.push_back(macchat::ChatMessage{macchat::Role::Assistant, FinalText(old)});
    }

    auto p = std::make_shared<Pipe>();
    p->hwnd = hwnd_;
    p->session = &s;
    p->turn = s.turns.size() - 1;
    pipe_ = p;
    const bool demo = demo_;
    std::thread([p, req, demo] {
        macchat::EventSink emit = [p](const Event& e) {
            bool post;
            {
                std::lock_guard<std::mutex> lock(p->m);
                post = p->q.empty();
                p->q.push_back(e);
            }
            if (post) PostMessageW(p->hwnd, WM_MC_CHAT, 0, 0);
        };
        try {
            if (demo) macchat::DemoReply(req, emit, p->stop);
            else macchat::Reply(req, emit, p->stop);
        } catch (...) {
            Event e;
            e.type = EventType::Error;
            e.text = L"The backend stopped with an error.";
            emit(e);
        }
        // Make sure the reply always ends.
        Event done;
        done.type = EventType::Done;
        emit(done);
    }).detach();
    input_.clear();
    caret_ = 0;
    selectAll_ = false;
    inputScroll_ = 0;
    SaveChat(s); // the question is kept even if MacClone closes before the reply ends
    SortChats();
    Repaint();
}

void ChatWindow::StopReply() {
    if (!pipe_) return;
    pipe_->stop = true;
    if (!demo_) macchat::Stop();
    Session* s = pipe_->session;
    if (s && pipe_->turn < s->turns.size()) Finish(s->turns[pipe_->turn], true, false);
    pipe_.reset();
    if (s) SaveChat(*s);
    Repaint();
}

void ChatWindow::Finish(Turn& t, bool stopped, bool failed) {
    if (!t.streaming) return;
    t.streaming = false;
    t.stopped = stopped;
    t.failed = failed;
    t.finished = Gfx::Get().FrameNow();
    for (Block& b : t.blocks) {
        if (b.running) {
            b.running = false;
            if (stopped && b.kind == Block::Tool) b.ok = false;
            b.end = t.finished;
        }
        if (b.kind == Block::Thinking || b.kind == Block::Tool || b.kind == Block::Edit) b.open = false;
    }
    // A finished reply folds its activity away, like a Mac app tidies a finished task.
    int activity = 0;
    for (const Block& b : t.blocks) activity += IsActivity(b) ? 1 : 0;
    t.activityOpen = activity == 0 || failed;
}

void ChatWindow::Drain() {
    if (!pipe_) return;
    std::vector<Event> q;
    {
        std::lock_guard<std::mutex> lock(pipe_->m);
        q.swap(pipe_->q);
    }
    Session* s = pipe_->session;
    if (!s || pipe_->turn >= s->turns.size()) return;
    Turn& t = s->turns[pipe_->turn];
    for (const Event& e : q) {
        if (!t.streaming) break;
        Apply(*s, t, e);
    }
    if (!t.streaming) {
        pipe_.reset();
        SaveChat(*s);
    }
    Repaint();
}

void ChatWindow::Apply(Session& s, Turn& t, const Event& e) {
    const double now = Gfx::Get().FrameNow();
    auto find = [&](const std::wstring& id) -> Block* {
        for (auto it = t.blocks.rbegin(); it != t.blocks.rend(); ++it)
            if (!id.empty() && it->id == id) return &*it;
        return nullptr;
    };
    auto push = [&](Block::Kind k) -> Block& {
        Block b;
        b.kind = k;
        b.born = b.start = now;
        t.blocks.push_back(std::move(b));
        return t.blocks.back();
    };
    auto endThinking = [&] {
        for (Block& b : t.blocks)
            if (b.kind == Block::Thinking && b.running) {
                b.running = false;
                b.end = now;
            }
    };
    switch (e.type) {
    case EventType::ThinkingDelta: {
        Block* b = t.blocks.empty() || t.blocks.back().kind != Block::Thinking || !t.blocks.back().running ? nullptr : &t.blocks.back();
        if (!b) b = &push(Block::Thinking);
        b->body += e.text;
        break;
    }
    case EventType::ThinkingEnd: endThinking(); break;
    case EventType::TextDelta: {
        endThinking();
        Block* b = t.blocks.empty() || t.blocks.back().kind != Block::Text ? nullptr : &t.blocks.back();
        if (!b) b = &push(Block::Text);
        b->body += e.text;
        b->running = false;
        break;
    }
    case EventType::ToolStart: {
        endThinking();
        Block& b = push(Block::Tool);
        b.id = e.id;
        b.tool = e.tool;
        b.title = e.title;
        b.detail = e.detail;
        break;
    }
    case EventType::ToolOutput:
        if (Block* b = find(e.id)) {
            b->body += e.text;
            if (b->body.size() > 20000) b->body.erase(0, b->body.size() - 20000);
            b->bodyLaidLen = static_cast<size_t>(-1);
        }
        break;
    case EventType::ToolEnd:
        if (Block* b = find(e.id)) {
            b->running = false;
            b->ok = e.ok;
            b->result = e.text;
            b->end = now;
        }
        break;
    case EventType::FileEdit: {
        endThinking();
        Block* b = find(e.id);
        if (!b || b->kind != Block::Edit) {
            if (b && b->kind == Block::Tool) { // a tool call that turned out to be an edit
                b->kind = Block::Edit;
            } else {
                b = &push(Block::Edit);
            }
        }
        b->id = e.id;
        b->detail = e.detail;
        b->added = e.added;
        b->removed = e.removed;
        b->diff = e.diff;
        b->running = false;
        b->end = now;
        break;
    }
    case EventType::Todos: {
        Block* b = nullptr;
        for (Block& x : t.blocks)
            if (x.kind == Block::Todos) b = &x;
        if (!b) {
            b = &push(Block::Todos);
            b->open = true;
        }
        b->todos = e.todos;
        bool all = !e.todos.empty();
        for (const auto& it : e.todos) all = all && it.state == 2;
        b->running = !all;
        break;
    }
    case EventType::Error: {
        Block& b = push(Block::Error);
        b.body = e.text.empty() ? L"Something went wrong." : e.text;
        b.running = false;
        Finish(t, false, true);
        break;
    }
    case EventType::Compacted: {
        Block& b = push(Block::Tool);
        b.title = L"Compacted the chat to make room";
        b.detail = L"Older messages were summarized so the model can keep going";
        b.running = false;
        b.end = now;
        s.compacted = true;
        break;
    }
    case EventType::Done: {
        t.inTok = e.inputTokens;
        t.outTok = e.outputTokens;
        if (e.contextTokens > 0) {
            // A big drop after the chat was well over half full means the backend compacted it,
            // even when it didn't say so.
            const macchat::ModelInfo* m = Model(s);
            const int window = m ? m->contextWindow : 0;
            if (window > 0 && s.ctxUsed > window / 2 && e.contextTokens < s.ctxUsed * 6 / 10 && !s.compacted) {
                Block& b = push(Block::Tool);
                b.title = L"Compacted the chat to make room";
                b.running = false;
                b.end = now;
                s.compacted = true;
            }
            s.ctxUsed = e.contextTokens;
        }
        Finish(t, false, false);
        break;
    }
    }
}

std::wstring ChatWindow::FinalText(const Turn& t) const {
    std::wstring s;
    for (const Block& b : t.blocks)
        if (b.kind == Block::Text) {
            if (!s.empty()) s += L"\n\n";
            s += b.body;
        }
    return s;
}

bool ChatWindow::CopyText(const std::wstring& s) { return mc::CopyToClipboard(hwnd_, s); }

// What the Copy button under a reply copies: the answer, or when there is none (the reply
// failed), the error, so the message can be pasted somewhere.
std::wstring ChatWindow::CopyableText(const Turn& t) const {
    std::wstring s = FinalText(t);
    if (!s.empty()) return s;
    for (const Block& b : t.blocks)
        if (b.kind == Block::Error) {
            if (!s.empty()) s += L"\n\n";
            s += b.body;
        }
    return s;
}

// Lets the user point MacChat at the opencode program (opencode.exe, or npm's opencode.cmd).
void ChatWindow::ChooseBackend() {
    ComPtr<IFileOpenDialog> d;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d)))) return;
    const COMDLG_FILTERSPEC types[] = {{L"opencode", L"opencode*.exe;opencode*.cmd;opencode*.bat"},
                                       {L"Programs", L"*.exe;*.cmd;*.bat"}};
    d->SetFileTypes(2, types);
    d->SetTitle(L"Choose opencode");
    const std::wstring found = macchat::BackendPath();
    if (!found.empty()) {
        const std::wstring dir = found.substr(0, found.find_last_of(L'\\'));
        ComPtr<IShellItem> folder;
        if (SUCCEEDED(SHCreateItemFromParsingName(dir.c_str(), nullptr, IID_PPV_ARGS(&folder)))) d->SetFolder(folder.Get());
    }
    if (FAILED(d->Show(hwnd_))) return;
    ComPtr<IShellItem> item;
    PWSTR path = nullptr;
    if (FAILED(d->GetResult(&item)) || FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) || !path) return;
    App::Get().Cfg().chatOpencode = path;
    CoTaskMemFree(path);
    App::Get().SaveConfig();
    macchat::SetBackendPath(App::Get().Cfg().chatOpencode);
    Repaint();
}

void ChatWindow::OpenModelMenu() {
    std::vector<MenuItem> items;
    items.push_back(MenuItem::Header(demo_ ? L"Models (demo)" : L"Models"));
    for (size_t i = 0; i < models_.size(); ++i) {
        MenuItem it = MenuItem::Act(models_[i].name, [this, i] {
            Session& s = Cur();
            s.model = static_cast<int>(i);
            s.effort = models_[i].defaultEffort;
            if (!s.turns.empty()) SaveChat(s);
            Repaint();
        }, models_[i].provider);
        it.checked = static_cast<int>(i) == Cur().model;
        items.push_back(it);
    }
    if (!demo_) {
        items.push_back(MenuItem::Sep());
        const std::wstring now = App::Get().Cfg().chatOpencode;
        items.push_back(MenuItem::Act(L"Choose opencode…", [this] { ChooseBackend(); },
                                      now.empty() ? L"Found by itself" : L"Picked"));
        if (!now.empty())
            items.push_back(MenuItem::Act(L"Find opencode by itself", [] {
                App::Get().Cfg().chatOpencode.clear();
                App::Get().SaveConfig();
                macchat::SetBackendPath(L"");
            }));
    }
    POINT at;
    GetCursorPos(&at);
    App::Get().Menu().Open(std::move(items), at, true, 220);
}

void ChatWindow::TestReplay(const std::wstring& prompt, int events, bool expand) {
    NewChat();
    Session& s = Cur();
    Turn t;
    t.user = prompt;
    t.streaming = true;
    t.started = t.born = Gfx::Get().FrameNow() - 14;
    const macchat::ModelInfo* m = Model(s);
    t.model = m ? m->name : L"";
    t.modelKey = m ? m->id + L" " + m->name : L"";
    s.title = Short(prompt, 42);
    s.turns.push_back(std::move(t));
    macchat::Request req;
    req.history.push_back(macchat::ChatMessage{macchat::Role::User, prompt});
    req.effort = L"medium";
    std::vector<Event> all;
    std::atomic<bool> stop{false};
    // Collect the whole demo at once (no pauses), then apply as many events as asked.
    std::thread([&] {
        macchat::DemoInstant(true);
        macchat::DemoReply(req, [&](const Event& e) { all.push_back(e); }, stop);
    }).join();
    Turn& tt = s.turns.back();
    int n = 0, outputs = 0;
    for (const Event& e : all) {
        if (events >= 0 && n >= events) break;
        if (events == -2 && e.type == EventType::ToolOutput && ++outputs > 2) break;
        Apply(s, tt, e);
        ++n;
    }
    if (events == -1) Finish(tt, false, false);
    for (Block& b : tt.blocks) {
        b.born -= 5;
        b.shown = static_cast<float>(b.body.size());
        if (expand) b.open = true;
    }
    if (expand) tt.activityOpen = true;
    follow_ = true;
    Repaint();
}

ChatWindow::Stats ChatWindow::LastReplyStats() const {
    Stats st;
    if (sessions_.empty() || sessions_[cur_]->turns.empty()) return st;
    const Turn& t = sessions_[cur_]->turns.back();
    for (const Block& b : t.blocks) {
        st.thinking += b.kind == Block::Thinking;
        st.tools += b.kind == Block::Tool;
        st.edits += b.kind == Block::Edit;
        st.todos += b.kind == Block::Todos;
        st.errors += b.kind == Block::Error;
        if (b.kind == Block::Text) st.textChars += static_cast<int>(b.body.size());
    }
    st.streaming = t.streaming;
    st.done = !t.streaming && !t.stopped && !t.failed;
    return st;
}


// ---------------------------------------------------------------------------------------------
// The chat list: saving, ordering, pinning, renaming

void ChatWindow::SaveChat(Session& s) {
    if (storeDir_.empty() || s.turns.empty()) return;
    CreateDirectoryW(storeDir_.c_str(), nullptr);
    const macchat::ModelInfo* m = Model(s);
    std::wstring o = L"MacChat 1\n";
    o += L"chat\t" + Esc(s.id) + L"\t" + (s.pinned ? L"1" : L"0") + L"\t" + std::to_wstring(s.updated) + L"\t" +
         Esc(m ? m->id : L"") + L"\t" + std::to_wstring(s.effort) + L"\t" + Esc(demo_ ? L"" : macchat::BackendSession(s.id)) + L"\t" +
         std::to_wstring(s.ctxUsed) + L"\t" + (s.compacted ? L"1" : L"0") + L"\n";
    o += L"title\t" + Esc(s.title) + L"\n";
    for (const Turn& t : s.turns) {
        const bool cut = t.streaming; // saved mid-reply: comes back as stopped
        wchar_t took[32];
        swprintf(took, 32, L"%.1f", std::max(0.0, (t.streaming ? Gfx::Get().FrameNow() : t.finished) - t.started));
        o += L"turn\t" + std::to_wstring(t.inTok) + L"\t" + std::to_wstring(t.outTok) + L"\t" + ((t.stopped || cut) ? L"1" : L"0") + L"\t" +
             (t.failed ? L"1" : L"0") + L"\t" + Esc(t.model) + L"\t" + Esc(t.effort) + L"\t" + took + L"\t" + Esc(t.modelKey) + L"\n";
        o += L"user\t" + Esc(t.user) + L"\n";
        for (const Block& b : t.blocks) {
            swprintf(took, 32, L"%.1f", std::max(0.0, b.end - b.start));
            o += L"block\t" + std::to_wstring(static_cast<int>(b.kind)) + L"\t" + std::to_wstring(static_cast<int>(b.tool)) + L"\t" +
                 (b.ok ? L"1" : L"0") + L"\t" + std::to_wstring(b.added) + L"\t" + std::to_wstring(b.removed) + L"\t" + took + L"\n";
            if (!b.title.empty()) o += L"f\ttitle\t" + Esc(b.title) + L"\n";
            if (!b.detail.empty()) o += L"f\tdetail\t" + Esc(b.detail) + L"\n";
            if (!b.body.empty()) o += L"f\tbody\t" + Esc(b.body) + L"\n";
            if (!b.result.empty()) o += L"f\tresult\t" + Esc(b.result) + L"\n";
            size_t n = 0;
            for (const auto& d : b.diff) {
                if (++n > 600) break;
                o += L"diff\t" + std::wstring(1, d.kind == L'\t' ? L' ' : d.kind) + L"\t" + Esc(d.text) + L"\n";
            }
            for (const auto& td : b.todos) o += L"todo\t" + std::to_wstring(td.state) + L"\t" + Esc(td.text) + L"\n";
        }
    }
    const std::string bytes = mc::WideToUtf8(o);
    const std::wstring path = storeDir_ + L"\\" + s.id + L".chat", tmp = path + L".tmp";
    HANDLE f = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    DWORD wrote = 0;
    const bool ok = WriteFile(f, bytes.data(), static_cast<DWORD>(bytes.size()), &wrote, nullptr) && wrote == bytes.size();
    CloseHandle(f);
    if (ok && MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) s.saved = true;
    else DeleteFileW(tmp.c_str());
}

void ChatWindow::ForgetChat(const Session& s) {
    if (storeDir_.empty()) return;
    DeleteFileW((storeDir_ + L"\\" + s.id + L".chat").c_str());
    if (!demo_) macchat::SetBackendSession(s.id, L"");
}

void ChatWindow::LoadChats() {
    if (storeDir_.empty()) return;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((storeDir_ + L"\\*.chat").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    const double old = Gfx::Get().FrameNow() - 1000; // long ago: nothing animates in
    int loaded = 0;
    do {
        const std::wstring path = storeDir_ + L"\\" + fd.cFileName;
        HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        if (f == INVALID_HANDLE_VALUE) continue;
        std::string bytes;
        LARGE_INTEGER size{};
        if (GetFileSizeEx(f, &size) && size.QuadPart > 0 && size.QuadPart < 64ll * 1024 * 1024) {
            bytes.resize(static_cast<size_t>(size.QuadPart));
            DWORD got = 0;
            if (!ReadFile(f, &bytes[0], static_cast<DWORD>(bytes.size()), &got, nullptr)) got = 0;
            bytes.resize(got);
        }
        CloseHandle(f);
        const std::wstring text = mc::Utf8ToWide(bytes);
        if (text.rfind(L"MacChat 1\n", 0) != 0) continue;
        auto s = std::make_unique<Session>();
        std::wstring backend;
        Turn* t = nullptr;
        Block* b = nullptr;
        size_t i = 0;
        while (i < text.size()) {
            size_t j = text.find(L'\n', i);
            if (j == std::wstring::npos) j = text.size();
            const std::vector<std::wstring> v = Fields(text.substr(i, j - i));
            i = j + 1;
            const std::wstring& k = v[0];
            if (k == L"chat" && v.size() >= 9) {
                s->id = v[1];
                s->pinned = v[2] == L"1";
                s->updated = wcstoull(v[3].c_str(), nullptr, 10);
                s->model = std::min<int>(1, static_cast<int>(models_.size()) - 1);
                for (size_t mi = 0; mi < models_.size(); ++mi)
                    if (models_[mi].id == v[4]) s->model = static_cast<int>(mi);
                s->effort = ToInt(v[5]);
                backend = v[6];
                s->ctxUsed = ToInt(v[7]);
                s->compacted = v[8] == L"1";
            } else if (k == L"title" && v.size() >= 2) {
                s->title = v[1];
            } else if (k == L"turn" && v.size() >= 8) {
                s->turns.emplace_back();
                t = &s->turns.back();
                b = nullptr;
                t->inTok = ToInt(v[1]);
                t->outTok = ToInt(v[2]);
                t->stopped = v[3] == L"1";
                t->failed = v[4] == L"1";
                t->model = v[5];
                t->effort = v[6];
                t->born = t->started = old;
                t->finished = old + ToNum(v[7]);
                if (v.size() >= 9) t->modelKey = v[8];
            } else if (k == L"user" && t && v.size() >= 2) {
                t->user = v[1];
            } else if (k == L"block" && t && v.size() >= 7) {
                t->blocks.emplace_back();
                b = &t->blocks.back();
                b->kind = static_cast<Block::Kind>(mc::Clamp(static_cast<float>(ToInt(v[1])), 0, 5));
                b->tool = static_cast<ToolKind>(mc::Clamp(static_cast<float>(ToInt(v[2])), 0, 6));
                b->ok = v[3] == L"1";
                b->added = ToInt(v[4]);
                b->removed = ToInt(v[5]);
                b->running = false;
                b->born = b->start = old;
                b->end = old + ToNum(v[6]);
            } else if (k == L"f" && b && v.size() >= 3) {
                if (v[1] == L"title") b->title = v[2];
                else if (v[1] == L"detail") b->detail = v[2];
                else if (v[1] == L"body") b->body = v[2];
                else if (v[1] == L"result") b->result = v[2];
            } else if (k == L"diff" && b && v.size() >= 3) {
                b->diff.push_back(macchat::DiffLine{v[1].empty() ? L' ' : v[1][0], v[2]});
            } else if (k == L"todo" && b && v.size() >= 3) {
                b->todos.push_back(macchat::TodoItem{v[2], ToInt(v[1])});
            }
        }
        if (s->id.empty() || s->turns.empty()) continue;
        for (Turn& tt : s->turns) {
            int activity = 0;
            for (Block& bb : tt.blocks) {
                bb.shown = static_cast<float>(bb.body.size());
                bb.open = bb.kind == Block::Todos;
                activity += IsActivity(bb) ? 1 : 0;
            }
            tt.activityOpen = activity == 0 || tt.failed;
        }
        if (s->title.empty()) s->title = Short(s->turns.front().user, 42);
        if (s->effort < 0) s->effort = 0;
        s->born = old;
        s->saved = true;
        FILETIME u{static_cast<DWORD>(s->updated), static_cast<DWORD>(s->updated >> 32)};
        FileTimeToSystemTime(&u, &s->when);
        if (!backend.empty() && !demo_) macchat::SetBackendSession(s->id, backend);
        sessions_.push_back(std::move(s));
        ++loaded;
    } while (FindNextFileW(h, &fd) && loaded < 2000);
    FindClose(h);
    cur_ = 0;
    SortChats();
    if (loaded) mc::Log(L"MacChat: %d chats loaded", loaded);
}

void ChatWindow::SortChats() {
    if (sessions_.empty()) return;
    const Session* keep = sessions_[std::min(cur_, sessions_.size() - 1)].get();
    const Session* renamed = renaming_ >= 0 && renaming_ < static_cast<int>(sessions_.size()) ? sessions_[renaming_].get() : nullptr;
    std::stable_sort(sessions_.begin(), sessions_.end(), [](const std::unique_ptr<Session>& a, const std::unique_ptr<Session>& b) {
        if (a->pinned != b->pinned) return a->pinned;
        return a->updated > b->updated;
    });
    for (size_t i = 0; i < sessions_.size(); ++i) {
        if (sessions_[i].get() == keep) cur_ = i;
        if (sessions_[i].get() == renamed) renaming_ = static_cast<int>(i);
    }
}

void ChatWindow::DeleteChat(size_t i) {
    if (i >= sessions_.size()) return;
    if (pipe_ && pipe_->session == sessions_[i].get()) StopReply();
    if (renaming_ >= 0) EndRename(false);
    ForgetChat(*sessions_[i]);
    sessions_.erase(sessions_.begin() + static_cast<long>(i));
    if (sessions_.empty()) {
        cur_ = 0;
        NewChat();
    } else if (cur_ >= sessions_.size() || cur_ == i) {
        cur_ = std::min(i, sessions_.size() - 1);
        follow_ = true;
        scroll_ = scrollTarget_ = 1e6f;
        scrollS_ = Sp{};
    } else if (cur_ > i) {
        --cur_;
    }
    Repaint();
}

void ChatWindow::OpenChatMenu(size_t i) {
    if (i >= sessions_.size()) return;
    const Session* who = sessions_[i].get();
    auto index = [this, who]() -> int {
        for (size_t k = 0; k < sessions_.size(); ++k)
            if (sessions_[k].get() == who) return static_cast<int>(k);
        return -1;
    };
    std::vector<MenuItem> items;
    items.push_back(MenuItem::Act(L"Rename", [this, index] {
        const int k = index();
        if (k >= 0) StartRename(static_cast<size_t>(k));
    }));
    items.push_back(MenuItem::Act(who->pinned ? L"Unpin" : L"Pin", [this, index] {
        const int k = index();
        if (k < 0) return;
        Session& s = *sessions_[k];
        s.pinned = !s.pinned;
        SaveChat(s);
        SortChats();
        Repaint();
    }));
    items.push_back(MenuItem::Act(L"Copy Chat Text", [this, index] {
        const int k = index();
        if (k < 0) return;
        const Session& s = *sessions_[k];
        std::wstring all = s.title + L"\n\n";
        for (const Turn& t : s.turns) all += L"You: " + t.user + L"\n\nMacChat: " + CopyableText(t) + L"\n\n";
        CopyText(all);
    }));
    items.push_back(MenuItem::Sep());
    items.push_back(MenuItem::Act(L"Delete Chat", [this, index] {
        const int k = index();
        if (k >= 0) DeleteChat(static_cast<size_t>(k));
    }));
    POINT at;
    GetCursorPos(&at);
    App::Get().Menu().Open(std::move(items), at, false, 180);
}

void ChatWindow::StartRename(size_t i) {
    if (i >= sessions_.size()) return;
    if (renaming_ >= 0) EndRename(true);
    renaming_ = static_cast<int>(i);
    renameText_ = sessions_[i]->title;
    renameAll_ = true;
    SetForegroundWindow(hwnd_);
    ResetCaret();
    Repaint();
}

void ChatWindow::EndRename(bool keep) {
    if (renaming_ < 0) return;
    const size_t i = static_cast<size_t>(renaming_);
    renaming_ = -1;
    if (keep && i < sessions_.size()) {
        std::wstring t = Short(renameText_, 80);
        while (!t.empty() && t.back() == L' ') t.pop_back();
        if (!t.empty() && t != sessions_[i]->title) {
            sessions_[i]->title = t;
            SaveChat(*sessions_[i]);
        }
    }
    renameText_.clear();
    Repaint();
}

bool ChatWindow::RenameKey(WPARAM vk) {
    const bool ctrl = GetKeyState(VK_CONTROL) < 0;
    switch (vk) {
    case VK_RETURN: EndRename(true); return true;
    case VK_ESCAPE: EndRename(false); return true;
    case VK_BACK:
        if (renameAll_ || ctrl) renameText_.clear();
        else if (!renameText_.empty()) renameText_.pop_back();
        renameAll_ = false;
        break;
    case VK_DELETE:
        if (renameAll_) renameText_.clear();
        renameAll_ = false;
        break;
    case 'A':
        if (ctrl) renameAll_ = !renameText_.empty();
        break;
    case 'V':
        if (ctrl && OpenClipboard(hwnd_)) {
            std::wstring add;
            if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
                if (const wchar_t* p = static_cast<const wchar_t*>(GlobalLock(h))) {
                    for (; *p && add.size() < 200; ++p) add += (*p == L'\r' || *p == L'\n' || *p == L'\t') ? L' ' : *p;
                    GlobalUnlock(h);
                }
            }
            CloseClipboard();
            if (renameAll_) renameText_.clear();
            renameAll_ = false;
            renameText_ += add;
        }
        break;
    default: return GetKeyState(VK_MENU) >= 0; // other keys stay out of the message box while naming (Alt+F4 still works)
    }
    ResetCaret();
    Repaint();
    return true;
}

std::wstring ChatWindow::TestSaveLoad(const std::wstring& dir) {
    if (sessions_.empty() || Cur().turns.empty()) return L"no chat to save";
    const std::wstring was = storeDir_;
    storeDir_ = dir;
    Session& s = Cur();
    s.title = L"Tab\there, new\nline \\ and ünïcode ✓";
    s.pinned = true;
    s.ctxUsed = 4321;
    SaveChat(s);
    std::vector<std::unique_ptr<Session>> keep;
    keep.swap(sessions_);
    const size_t keepCur = cur_;
    LoadChats();
    std::wstring why;
    const Session* back = nullptr;
    for (const auto& x : sessions_)
        if (x->id == s.id) back = x.get();
    if (!back) why = L"saved chat not found";
    else if (back->title != s.title) why = L"title differs";
    else if (!back->pinned || back->ctxUsed != 4321) why = L"pin or context differs";
    else if (back->turns.size() != s.turns.size()) why = L"turn count differs";
    else {
        for (size_t i = 0; i < s.turns.size() && why.empty(); ++i) {
            const Turn &a = s.turns[i], &b = back->turns[i];
            if (a.user != b.user || a.blocks.size() != b.blocks.size() || a.modelKey != b.modelKey) why = L"turn " + std::to_wstring(i) + L" differs";
            for (size_t k = 0; k < a.blocks.size() && why.empty(); ++k) {
                const Block &x = a.blocks[k], &y = b.blocks[k];
                if (x.kind != y.kind || x.body != y.body || x.title != y.title || x.detail != y.detail || x.diff.size() != y.diff.size() ||
                    x.todos.size() != y.todos.size())
                    why = L"block " + std::to_wstring(k) + L" of turn " + std::to_wstring(i) + L" differs";
            }
        }
    }
    ForgetChat(s);
    sessions_.swap(keep);
    cur_ = keepCur;
    s.pinned = false;
    s.ctxUsed = 0;
    storeDir_ = was;
    RemoveDirectoryW(dir.c_str());
    return why;
}

bool ChatWindow::TestRename(const std::wstring& name) {
    if (sessions_.empty()) return false;
    StartRename(cur_);
    OnChar(L'x'); // replaces the selected old name
    RenameKey(VK_BACK);
    for (wchar_t c : name) OnChar(c);
    RenameKey(VK_RETURN);
    return renaming_ < 0 && Cur().title == name;
}

void ChatWindow::TestFillList() {
    struct Fake {
        const wchar_t* title;
        int model, daysAgo;
        bool pinned;
    };
    const Fake fakes[] = {{L"Rounded corners on every window", 0, 0, true}, {L"Weekly grocery list", 1, 3, true},
                          {L"Explain dock magnification", 1, 0, false},   {L"Rename photos by date", 2, 1, false},
                          {L"Bali trip, three relaxed days", 0, 5, false}, {L"Fix the build on CI", 2, 20, false}};
    const uint64_t now = NowFileTime();
    for (const Fake& f : fakes) {
        auto s = std::make_unique<Session>();
        s->id = L"test-" + std::to_wstring(++chatCounter_);
        s->title = f.title;
        s->pinned = f.pinned;
        s->model = std::min<int>(f.model, static_cast<int>(models_.size()) - 1);
        s->updated = now - static_cast<uint64_t>(f.daysAgo) * 864000000000ull - 600000000ull * chatCounter_;
        Turn t;
        t.user = f.title;
        t.model = models_[s->model].name;
        t.modelKey = models_[s->model].id + L" " + models_[s->model].name;
        Block b;
        b.kind = Block::Text;
        b.body = L"Sure.";
        b.running = false;
        b.shown = 5;
        t.blocks.push_back(b);
        s->turns.push_back(std::move(t));
        sessions_.push_back(std::move(s));
    }
    SortChats();
    Repaint();
}

// ---------------------------------------------------------------------------------------------
// Input

void ChatWindow::ResetCaret() {
    caretOn_ = true;
    if (hwnd_) SetTimer(hwnd_, kCaretTimer, 530, nullptr);
}

void ChatWindow::Insert(const std::wstring& s) {
    if (selectAll_) {
        input_.clear();
        caret_ = 0;
        selectAll_ = false;
    }
    std::wstring clean;
    for (wchar_t c : s)
        if (c == L'\n' || c == L'\t' || c >= 32) clean += c == L'\t' ? L' ' : c;
    if (input_.size() + clean.size() > 20000) clean.resize(20000 - std::min<size_t>(20000, input_.size()));
    input_.insert(caret_, clean);
    caret_ += clean.size();
    ResetCaret();
}

void ChatWindow::Backspace(bool word) {
    if (selectAll_) {
        input_.clear();
        caret_ = 0;
        selectAll_ = false;
        return;
    }
    if (caret_ == 0) return;
    size_t from = caret_ - 1;
    if (word) {
        while (from > 0 && input_[from] == L' ') --from;
        while (from > 0 && input_[from - 1] != L' ' && input_[from - 1] != L'\n') --from;
    }
    input_.erase(from, caret_ - from);
    caret_ = from;
    ResetCaret();
}

void ChatWindow::DeleteFwd() {
    if (selectAll_) {
        Backspace(false);
        return;
    }
    if (caret_ < input_.size()) input_.erase(caret_, 1);
    ResetCaret();
}

bool ChatWindow::OnKey(WPARAM vk) {
    if (renaming_ >= 0) return RenameKey(vk);
    const bool ctrl = GetKeyState(VK_CONTROL) < 0, shift = GetKeyState(VK_SHIFT) < 0;
    switch (vk) {
    case VK_RETURN:
        if (shift) Insert(L"\n");
        else if (pipe_ && input_.empty()) return true;
        else Send(input_);
        return true;
    case VK_ESCAPE:
        if (pipe_) StopReply();
        else if (selectAll_) selectAll_ = false;
        return true;
    case VK_BACK: Backspace(ctrl); return true;
    case VK_DELETE: DeleteFwd(); return true;
    case VK_LEFT:
        selectAll_ = false;
        if (caret_ > 0) --caret_;
        ResetCaret();
        return true;
    case VK_RIGHT:
        selectAll_ = false;
        if (caret_ < input_.size()) ++caret_;
        ResetCaret();
        return true;
    case VK_HOME:
        selectAll_ = false;
        if (ctrl) caret_ = 0;
        else while (caret_ > 0 && input_[caret_ - 1] != L'\n') --caret_;
        ResetCaret();
        return true;
    case VK_END:
        selectAll_ = false;
        if (ctrl) caret_ = input_.size();
        else while (caret_ < input_.size() && input_[caret_] != L'\n') ++caret_;
        ResetCaret();
        return true;
    case VK_UP:
    case VK_DOWN:
        if (input_.empty()) {
            OnWheel(vk == VK_UP ? 1.0f : -1.0f);
            return true;
        }
        return false;
    case VK_PRIOR:
    case VK_NEXT: OnWheel(vk == VK_PRIOR ? 4.0f : -4.0f); return true;
    }
    if (ctrl) {
        switch (vk) {
        case 'A': selectAll_ = !input_.empty(); return true;
        case 'C':
            if (selectAll_) CopyText(input_);
            return true;
        case 'X':
            if (selectAll_) {
                CopyText(input_);
                Backspace(false);
            }
            return true;
        case 'V':
            if (OpenClipboard(hwnd_)) {
                std::wstring s;
                if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
                    if (const wchar_t* p = static_cast<const wchar_t*>(GlobalLock(h))) {
                        for (; *p && s.size() < 20000; ++p)
                            if (*p != L'\r') s += *p;
                        GlobalUnlock(h);
                    }
                }
                CloseClipboard();
                Insert(s);
            }
            return true;
        case 'N': NewChat(); return true;
        case 'W': Close(); return true;
        }
    }
    return false;
}

void ChatWindow::OnChar(wchar_t c) {
    if (c < 32 || c == 127) return; // Enter, Backspace and Ctrl keys are handled in OnKey
    if (GetKeyState(VK_CONTROL) < 0 && GetKeyState(VK_MENU) >= 0) return;
    if (renaming_ >= 0) {
        if (renameAll_) renameText_.clear();
        renameAll_ = false;
        if (renameText_.size() < 120) renameText_ += c;
        ResetCaret();
        Repaint();
        return;
    }
    Insert(std::wstring(1, c));
    Repaint();
}

void ChatWindow::OnWheel(float notches) {
    if (MouseX() < kShadow + kSide) {
        // Over the chat list: scroll the list.
        sideScrollTarget_ = mc::Clamp(sideScrollTarget_ - notches * 68, 0, std::max(0.0f, sideContentH_ - sideViewH_));
        Repaint();
        return;
    }
    const float maxScroll = std::max(0.0f, contentH_ - viewH_);
    scrollTarget_ = mc::Clamp(scrollTarget_ - notches * 96, 0, maxScroll);
    follow_ = scrollTarget_ >= maxScroll - 4;
    scrolledAt_ = Gfx::Get().FrameNow();
    Repaint();
}

void ChatWindow::OnClick(int id) {
    // A click anywhere but the name being edited keeps the new name.
    if (renaming_ >= 0 && id != kIdRename) EndRename(true);
    if (id == kIdRename) {
        renameAll_ = false;
        ResetCaret();
    } else if (id == kIdClose) {
        Close();
    } else if (id == kIdMin) {
        ShowWindow(hwnd_, SW_MINIMIZE);
    } else if (id == kIdNew) {
        NewChat();
    } else if (id == kIdModel) {
        OpenModelMenu();
    } else if (id == kIdSend) {
        if (pipe_) StopReply();
        else Send(input_);
    } else if (id == kIdDown) {
        follow_ = true;
        scrollTarget_ = std::max(0.0f, contentH_ - viewH_);
    } else if (id == kIdComposer) {
        selectAll_ = false;
        if (inputLayout_) {
            BOOL trailing = FALSE, inside = FALSE;
            DWRITE_HIT_TEST_METRICS m = {};
            inputLayout_->HitTestPoint(MouseX() - inputRect_.left, MouseY() - inputRect_.top + inputScroll_, &trailing, &inside, &m);
            caret_ = std::min<size_t>(input_.size(), m.textPosition + (trailing ? m.length : 0));
        }
        ResetCaret();
    } else if (id >= kIdEffort0 && id < kIdEffort0 + 10) {
        Cur().effort = id - kIdEffort0;
    } else if (id >= kIdChatMenu0 && id < kIdChatMenu0 + 2000) {
        OpenChatMenu(static_cast<size_t>(id - kIdChatMenu0));
    } else if (id >= kIdSession0 && id < kIdChip0) {
        const size_t i = static_cast<size_t>(id - kIdSession0);
        if (i < sessions_.size() && i != cur_) {
            // Leave an empty new chat behind only if it was never used.
            cur_ = i;
            follow_ = true;
            scroll_ = scrollTarget_ = 1e6f; // to the end of that chat
            scrollS_ = Sp{};
        }
    } else if (id >= kIdChip0 && id < kIdChip0 + 10) {
        Send(kChips[id - kIdChip0][0]);
    } else if (id >= kIdBlock0) {
        const size_t ti = static_cast<size_t>((id - kIdBlock0) / 256);
        const int part = (id - kIdBlock0) % 256;
        Session& s = Cur();
        if (ti < s.turns.size()) {
            Turn& t = s.turns[ti];
            if (part == 250) t.activityOpen = !t.activityOpen;
            else if (part == 251) {
                t.copyOk = CopyText(CopyableText(t));
                t.copiedAt = Gfx::Get().FrameNow();
                SetTimer(hwnd_, kCopiedTimer, 1600, nullptr);
            } else if (part < static_cast<int>(t.blocks.size())) {
                t.blocks[part].open = !t.blocks[part].open;
            }
        }
    }
    Repaint();
}

void ChatWindow::OnRightClick(int id) {
    if (id >= kIdChatMenu0 && id < kIdChatMenu0 + 2000) id = id - kIdChatMenu0 + kIdSession0;
    if (id < kIdSession0 || id >= kIdChip0) return;
    OpenChatMenu(static_cast<size_t>(id - kIdSession0));
}

bool ChatWindow::ExtraAnimating() {
    if (!Visible() || Closing() || IsIconic(hwnd_)) return false;
    if (moving_) return true;
    // A reply on screen that is still coming in: spinners, shimmer and streaming text move.
    if (!sessions_.empty())
        for (const Turn& t : Cur().turns)
            if (t.streaming) return true;
    return false;
}

bool ChatWindow::DragsWindow(float x, float y) {
    if (y < kShadow || y > kShadow + kTitleH || x < kShadow || x > Dw() - kShadow) return false;
    return x > kShadow + 84; // not over the traffic lights
}

void ChatWindow::OnWindowMoved() { App::Get().GlassChanged(); }

LRESULT ChatWindow::HandleMore(UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_MC_CHAT:
        Drain();
        return 0;
    case WM_TIMER:
        if (w == kCaretTimer) {
            if (GetForegroundWindow() != hwnd_ || !Visible()) {
                KillTimer(hwnd_, kCaretTimer);
                caretOn_ = false;
            } else {
                caretOn_ = !caretOn_;
            }
            Repaint();
            return 0;
        }
        if (w == kCopiedTimer) {
            KillTimer(hwnd_, kCopiedTimer);
            Repaint();
            return 0;
        }
        break;
    case WM_ACTIVATE:
        if (LOWORD(w) != WA_INACTIVE) ResetCaret();
        else if (renaming_ >= 0) EndRename(true);
        Repaint();
        break;
    case WM_MOVE: {
        RECT r;
        GetWindowRect(hwnd_, &r);
        x_ = r.left;
        y_ = r.top;
        return 0;
    }
    case WM_CLOSE:
        Close();
        return 0;
    }
    return Surface::Handle(m, w, l);
}

// ---------------------------------------------------------------------------------------------
// Drawing helpers

float ChatWindow::Step(Sp& s, float target, float omega, float zeta) {
    if (!s.set) {
        s.x = target;
        s.v = 0;
        s.set = true;
        return target;
    }
    if (App::Get().Cfg().reduceMotion) omega *= 1.8f;
    if (mc::SpringStep(s.x, s.v, target, omega, zeta, FrameDt())) moving_ = true;
    return s.x;
}

void ChatWindow::EnsureFormats() {
    const std::wstring fam = FontFamily() + (Th().dark ? L"" : L"");
    if (fBody_ && fontFor_ == fam) return;
    fontFor_ = fam;
    auto* dw = Gfx::Get().DWrite();
    if (monoFamily_.empty()) {
        ComPtr<IDWriteFontCollection> sys;
        dw->GetSystemFontCollection(&sys);
        for (const wchar_t* f : {L"Cascadia Mono", L"Cascadia Code", L"Consolas", L"JetBrains Mono", L"Courier New"}) {
            UINT32 idx = 0;
            BOOL exists = FALSE;
            if (sys && SUCCEEDED(sys->FindFamilyName(f, &idx, &exists)) && exists) {
                monoFamily_ = f;
                break;
            }
        }
        if (monoFamily_.empty()) monoFamily_ = L"Consolas";
    }
    auto make = [&](ComPtr<IDWriteTextFormat>& out, float px, DWRITE_FONT_WEIGHT wt, float line, bool mono) {
        out.Reset();
        dw->CreateTextFormat(mono ? monoFamily_.c_str() : FontFamily().c_str(), mono ? nullptr : FontCollection(), wt,
                             DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, px, L"", &out);
        if (!out) return;
        out->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        out->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM, line, line * 0.78f);
    };
    make(fBody_, 14.0f, DWRITE_FONT_WEIGHT_NORMAL, 21.5f, false);
    make(fUser_, 14.0f, DWRITE_FONT_WEIGHT_NORMAL, 20.5f, false);
    make(fHead_, 15.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, 22.0f, false);
    make(fThink_, 13.0f, DWRITE_FONT_WEIGHT_NORMAL, 19.5f, false);
    make(fSmall_, 12.0f, DWRITE_FONT_WEIGHT_NORMAL, 16.0f, false);
    make(fMono_, 12.5f, DWRITE_FONT_WEIGHT_NORMAL, 18.0f, true);
    for (auto& s : sessions_)
        for (Turn& t : s->turns) {
            t.userLayout.Reset();
            t.userW = -1;
            for (Block& b : t.blocks) {
                b.paras.clear();
                b.parsedShown = static_cast<size_t>(-1);
                b.bodyLayout.Reset();
                b.bodyLaidLen = static_cast<size_t>(-1);
            }
        }
    inputLayout_.Reset();
    inputW_ = -1;
    g_shimmerText.clear();
}

IDWriteTextLayout* ChatWindow::Layout(ComPtr<IDWriteTextLayout>& slot, const std::wstring& s, IDWriteTextFormat* f, float w) {
    slot.Reset();
    if (!f) return nullptr;
    Gfx::Get().DWrite()->CreateTextLayout(s.c_str(), static_cast<UINT32>(s.size()), f, std::max(10.0f, w), 100000.0f, &slot);
    return slot.Get();
}

void ChatWindow::Spinner(ID2D1DeviceContext* dc, float cx, float cy, float r, D2D1_COLOR_F c) {
    const float a = static_cast<float>(std::fmod(FrameTime() * 300.0, 360.0));
    ArcStroke(dc, cx, cy, r, 0, 360, C(Alpha(c, 0.18f)), r * 0.32f);
    ArcStroke(dc, cx, cy, r, -a, -a + 100, C(c), r * 0.32f);
}

void ChatWindow::Shimmer(ID2D1DeviceContext* dc, const std::wstring& s, float x, float y, float px, D2D1_COLOR_F base) {
    auto& lay = g_shimmerText[s + (px > 13 ? L"|1" : L"|0")];
    if (!lay) {
        ComPtr<IDWriteTextFormat> f;
        Gfx::Get().DWrite()->CreateTextFormat(FontFamily().c_str(), FontCollection(), DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_FONT_STYLE_NORMAL,
                                              DWRITE_FONT_STRETCH_NORMAL, px, L"", &f);
        if (!f) return;
        f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        Gfx::Get().DWrite()->CreateTextLayout(s.c_str(), static_cast<UINT32>(s.size()), f.Get(), 1000, px * 2, &lay);
        if (!lay) return;
    }
    dc->DrawTextLayout(D2D1::Point2F(x, y), lay.Get(), Gfx::Get().Brush(C(base)), D2D1_DRAW_TEXT_OPTIONS_NONE);
    if (Gfx::IsWine()) return; // Wine draws gradient stops without their transparency
    // A soft highlight sweeps across the words, like a Mac's "thinking" label.
    if (!shimmer_ || shimmerGen_ != Gfx::Get().Generation() + (Th().dark ? 0 : 1000000)) {
        shimmer_.Reset();
        const D2D1_COLOR_F hi = Th().dark ? Rgba(255, 255, 255, 0.95f) : Rgba(0, 0, 0, 0.85f);
        D2D1_GRADIENT_STOP stops[3] = {{0.0f, Alpha(hi, 0)}, {0.5f, hi}, {1.0f, Alpha(hi, 0)}};
        ComPtr<ID2D1GradientStopCollection> coll;
        dc->CreateGradientStopCollection(stops, 3, &coll);
        if (coll) dc->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(D2D1::Point2F(0, 0), D2D1::Point2F(1, 0)), coll.Get(), &shimmer_);
        shimmerGen_ = Gfx::Get().Generation() + (Th().dark ? 0 : 1000000);
    }
    if (!shimmer_) return;
    DWRITE_TEXT_METRICS m = {};
    lay->GetMetrics(&m);
    const float span = m.width + 120;
    const float t = static_cast<float>(std::fmod(FrameTime() * 0.9, 1.4) / 1.4);
    const float cx = x - 60 + t * span;
    shimmer_->SetStartPoint(D2D1::Point2F(cx - 40, y));
    shimmer_->SetEndPoint(D2D1::Point2F(cx + 40, y));
    shimmer_->SetOpacity(g_alpha);
    dc->DrawTextLayout(D2D1::Point2F(x, y), lay.Get(), shimmer_.Get(), D2D1_DRAW_TEXT_OPTIONS_NONE);
}

// ---------------------------------------------------------------------------------------------
// Drawing

void ChatWindow::DrawUI(ID2D1DeviceContext* dc) {
    moving_ = false;
    g_alpha = 1.0f;
    EnsureFormats();
    const auto& th = Th();
    const D2D1_RECT_F win = D2D1::RectF(kShadow, kShadow, Dw() - kShadow, Dh() - kShadow);
    DrawGlass(dc, cache_, win, kRadius, true, 0.34f);

    // Sidebar, a touch lighter, with its own rounded left corners.
    const D2D1_RECT_F side = D2D1::RectF(win.left, win.top, win.left + kSide, win.bottom);
    dc->PushAxisAlignedClip(side, D2D1_ANTIALIAS_MODE_ALIASED);
    FillRR(dc, D2D1::RectF(side.left, side.top, side.right + 30, side.bottom), kRadius,
           th.dark ? Rgba(255, 255, 255, 0.045f) : Rgba(255, 255, 255, 0.38f));
    dc->PopAxisAlignedClip();
    dc->FillRectangle(D2D1::RectF(side.right, win.top, side.right + 1, win.bottom), Gfx::Get().Brush(th.separator));

    // Traffic lights.
    {
        const float cy = win.top + 24;
        const D2D1_COLOR_F lights[3] = {Rgba(255, 95, 87), Rgba(254, 188, 46), Rgba(140, 140, 140, 0.5f)};
        const bool hot = MouseX() >= win.left + 10 && MouseX() <= win.left + 80 && MouseY() >= win.top && MouseY() <= win.top + 44;
        for (int i = 0; i < 3; ++i) {
            const float cx = win.left + 24 + i * 20;
            if (i < 2) HitArea(i == 0 ? kIdClose : kIdMin, D2D1::RectF(cx - 8, cy - 8, cx + 8, cy + 8));
            FillCircle(dc, cx, cy, 6.2f, lights[i]);
            if (hot && i == 0) GClose(dc, D2D1::RectF(cx - 3.2f, cy - 3.2f, cx + 3.2f, cy + 3.2f), Rgba(90, 0, 0, 0.8f));
            if (hot && i == 1) dc->FillRectangle(D2D1::RectF(cx - 3.5f, cy - 0.6f, cx + 3.5f, cy + 0.6f), Gfx::Get().Brush(Rgba(120, 70, 0, 0.9f)));
        }
    }
    DrawSidebar(dc, side);

    const D2D1_RECT_F main = D2D1::RectF(side.right + 1, win.top, win.right, win.bottom);
    DrawTitle(dc, D2D1::RectF(main.left, main.top, main.right, main.top + kTitleH));

    // The conversation column.
    const float colW = std::min(720.0f, main.right - main.left - 72);
    const float colX = (main.left + main.right) / 2 - colW / 2;
    const D2D1_RECT_F col = D2D1::RectF(colX, main.top + kTitleH, colX + colW, main.bottom - 16);

    // The composer's height first (it grows with the text), then the messages above it.
    float composerH = 0;
    {
        const float textW = colW - 32;
        if (!inputLayout_ || inputLaid_ != input_ || inputW_ != textW) {
            Layout(inputLayout_, input_.empty() ? std::wstring(L" ") : input_ + L"​", fUser_.Get(), textW);
            inputLaid_ = input_;
            inputW_ = textW;
        }
        DWRITE_TEXT_METRICS m = {};
        if (inputLayout_) inputLayout_->GetMetrics(&m);
        const float textH = mc::Clamp(m.height, 20.5f, 20.5f * 7);
        composerH = Step(sideS_, 16 + textH + 12 + 32 + 10, 30.0f);
    }
    msgRect_ = D2D1::RectF(main.left, col.top, main.right, col.bottom - composerH - 6);
    viewH_ = msgRect_.bottom - msgRect_.top;

    Session& s = Cur();
    dc->PushAxisAlignedClip(msgRect_, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    if (s.turns.empty()) {
        DrawEmpty(dc, msgRect_);
        contentH_ = 0;
    } else {
        const float maxScroll = std::max(0.0f, contentH_ - viewH_);
        if (follow_) scrollTarget_ = maxScroll;
        scrollTarget_ = mc::Clamp(scrollTarget_, 0, maxScroll);
        if (scroll_ > maxScroll + 1 || scrollS_.x > maxScroll + 1) {
            scrollS_.x = maxScroll;
            scrollS_.v = 0;
        }
        scroll_ = Step(scrollS_, scrollTarget_, 26.0f);
        float y = msgRect_.top + 18 - scroll_;
        const float top = y;
        for (size_t i = 0; i < s.turns.size(); ++i) y = DrawTurn(dc, s.turns[i], i, y, colX, colW, true);
        contentH_ = y - top + 24;
    }
    dc->PopAxisAlignedClip();

    // Soft fade where the conversation meets the title bar.
    if (scroll_ > 2 && !s.turns.empty()) {
        for (int i = 0; i < 6; ++i)
            dc->FillRectangle(D2D1::RectF(msgRect_.left, msgRect_.top + i * 2, msgRect_.right, msgRect_.top + i * 2 + 2),
                              Gfx::Get().Brush(Alpha(th.separator, 0.5f * (6 - i) / 6)));
    }

    // Scrolled up: a round button back to the newest message.
    {
        const float maxScroll = std::max(0.0f, contentH_ - viewH_);
        const float a = Step(effortS_, (!s.turns.empty() && scrollTarget_ < maxScroll - 60) ? 1.0f : 0.0f, 20.0f);
        if (a > 0.01f) {
            const float cx = (col.left + col.right) / 2, cy = msgRect_.bottom - 22 + (1 - a) * 10;
            g_alpha = a;
            glass::Glass::DrawShadow(dc, D2D1::RectF(cx - 16, cy - 16, cx + 16, cy + 16), 16, 8, 0.25f * a);
            FillCircle(dc, cx, cy, 16, C(th.dark ? Rgba(60, 60, 66) : Rgba(255, 255, 255)));
            GChevron(dc, D2D1::RectF(cx - 6, cy - 5, cx + 6, cy + 7), C(th.text), 1);
            HitArea(kIdDown, D2D1::RectF(cx - 16, cy - 16, cx + 16, cy + 16));
            g_alpha = 1;
        }
    }

    DrawComposer(dc, col, col.bottom);
}

void ChatWindow::DrawSidebar(ID2D1DeviceContext* dc, const D2D1_RECT_F& side) {
    const auto& th = Th();
    // New chat.
    {
        const D2D1_RECT_F r = D2D1::RectF(side.left + 10, side.top + 50, side.right - 10, side.top + 84);
        const bool hot = HitArea(kIdNew, r);
        const float h = Anim(kIdNew, hot ? 1.0f : 0.0f, 18.0f);
        if (h > 0) FillRR(dc, r, 9, Alpha(th.hover, h));
        GCompose(dc, D2D1::RectF(r.left + 10, r.top + 9, r.left + 26, r.top + 25), th.text);
        Text(dc, L"New Chat", D2D1::RectF(r.left + 36, r.top, r.right - 8, r.bottom), 13.5f, th.text, kLeft, DWRITE_FONT_WEIGHT_MEDIUM);
        Text(dc, L"Ctrl+N", D2D1::RectF(r.left, r.top, r.right - 10, r.bottom), 11.5f, th.text3, kRight);
    }
    // The chats: pinned first, then by day, newest on top. The list scrolls when it is long.
    const float listTop = side.top + 92, listBottom = side.bottom - 70;
    struct Row {
        int chat = -1; // -1: a section title
        const wchar_t* head = nullptr;
    };
    std::vector<Row> rows;
    const wchar_t* lastHead = nullptr;
    for (size_t i = 0; i < sessions_.size(); ++i) {
        const Session& s = *sessions_[i];
        const wchar_t* head;
        if (s.pinned) head = L"Pinned";
        else {
            const int d = DaysAgo(s.updated);
            head = d == 0 ? L"Today" : d == 1 ? L"Yesterday" : d < 7 ? L"Previous 7 Days" : d < 30 ? L"Previous 30 Days" : L"Older";
        }
        if (head != lastHead) {
            rows.push_back(Row{-1, head});
            lastHead = head;
        }
        rows.push_back(Row{static_cast<int>(i), nullptr});
    }
    const float rowH = 34, headH = 30;
    float total = 8;
    for (const Row& r : rows) total += r.chat < 0 ? headH : rowH;
    sideContentH_ = total;
    sideViewH_ = listBottom - listTop;
    sideScrollTarget_ = mc::Clamp(sideScrollTarget_, 0, std::max(0.0f, sideContentH_ - sideViewH_));
    sideScroll_ = Step(sideScrollS_, sideScrollTarget_, 26.0f);

    dc->PushAxisAlignedClip(D2D1::RectF(side.left, listTop, side.right, listBottom), D2D1_ANTIALIAS_MODE_ALIASED);
    // Where the selected chat sits, so the highlight can glide to it.
    float selY = -1, y = 0;
    for (const Row& r : rows) {
        if (r.chat == static_cast<int>(cur_)) selY = y;
        y += r.chat < 0 ? headH : rowH;
    }
    if (selY >= 0) {
        const float sy = Step(sideSelS_, selY, 26.0f, 0.92f) + listTop - sideScroll_;
        FillRR(dc, D2D1::RectF(side.left + 10, sy, side.right - 10, sy + rowH - 2), 9, Alpha(th.accent, th.dark ? 0.32f : 0.20f));
    }
    y = listTop - sideScroll_;
    for (const Row& row : rows) {
        if (row.chat < 0) {
            if (y + headH > listTop && y < listBottom)
                Text(dc, row.head, D2D1::RectF(side.left + 20, y + 8, side.right - 10, y + headH), 11.5f, th.text3, kLeft,
                     DWRITE_FONT_WEIGHT_SEMI_BOLD);
            y += headH;
            continue;
        }
        const size_t i = static_cast<size_t>(row.chat);
        const D2D1_RECT_F r = D2D1::RectF(side.left + 10, y, side.right - 10, y + rowH - 2);
        y += rowH;
        if (r.bottom < listTop || r.top > listBottom) continue;
        const Session& s = *sessions_[i];
        const int rowId = kIdSession0 + static_cast<int>(i), menuId = kIdChatMenu0 + static_cast<int>(i);
        HitArea(rowId, D2D1::RectF(r.left, std::max(r.top, listTop), r.right, std::min(r.bottom, listBottom)));
        const bool hot = Hover(rowId) || Hover(menuId);
        if (hot && i != cur_) FillRR(dc, r, 9, th.hover);
        bool live = false;
        for (const Turn& t : s.turns) live = live || t.streaming;
        const float cy = (r.top + r.bottom) / 2;
        const macchat::ModelInfo* m = Model(s);
        ModelMark(dc, r.left + 19, cy, 8.5f, m ? m->id + L" " + m->name : L"");
        if (renaming_ == static_cast<int>(i)) {
            // The name, editable in place.
            const D2D1_RECT_F f = D2D1::RectF(r.left + 32, r.top + 3, r.right - 4, r.bottom - 3);
            HitArea(kIdRename, f);
            FillRR(dc, f, 7, th.dark ? Rgba(30, 30, 34, 0.95f) : Rgba(255, 255, 255, 0.95f));
            StrokeRR(dc, Inset(f, 0.5f, 0.5f), 7, Alpha(th.accent, 0.9f), 1.5f);
            const float tw = Measure(renameText_, 13.0f).width;
            const float room = f.right - f.left - 16;
            const float shift = std::max(0.0f, tw - room); // keep the end (and the caret) in view
            dc->PushAxisAlignedClip(Inset(f, 4, 2), D2D1_ANTIALIAS_MODE_ALIASED);
            if (renameAll_ && !renameText_.empty())
                FillRR(dc, D2D1::RectF(f.left + 7 - shift, cy - 9, f.left + 9 + tw - shift, cy + 9), 3, Alpha(th.accent, 0.35f));
            Text(dc, renameText_, D2D1::RectF(f.left + 8 - shift, f.top, f.right + 400, f.bottom), 13.0f, th.text);
            if (caretOn_ && !renameAll_) FillRR(dc, D2D1::RectF(f.left + 8 + tw - shift, cy - 8, f.left + 9.6f + tw - shift, cy + 8), 0.8f, th.accent);
            dc->PopAxisAlignedClip();
            continue;
        }
        const bool showMenu = !live && (hot || i == cur_);
        const float textRight = r.right - (live ? 26 : showMenu ? 30 : 10);
        Text(dc, s.title, D2D1::RectF(r.left + 34, r.top, textRight, r.bottom), 13.0f, th.text, kLeft,
             i == cur_ ? DWRITE_FONT_WEIGHT_MEDIUM : DWRITE_FONT_WEIGHT_NORMAL);
        if (live) Spinner(dc, r.right - 14, cy, 5, th.text2);
        else if (showMenu) {
            // "…": rename, pin, delete.
            const D2D1_RECT_F mb = D2D1::RectF(r.right - 28, cy - 11, r.right - 4, cy + 11);
            const bool mhot = HitArea(menuId, mb);
            if (mhot) FillRR(dc, mb, 7, th.dark ? Rgba(255, 255, 255, 0.12f) : Rgba(0, 0, 0, 0.08f));
            for (int d = -1; d <= 1; ++d) FillCircle(dc, (mb.left + mb.right) / 2 + d * 4.5f, cy, 1.5f, mhot ? th.text : th.text2);
        }
    }
    dc->PopAxisAlignedClip();
    // A hairline under the New Chat button once the list scrolls under it.
    if (sideScroll_ > 1)
        dc->FillRectangle(D2D1::RectF(side.left + 14, listTop, side.right - 14, listTop + 1), Gfx::Get().Brush(Alpha(th.separator, 0.8f)));

    // Where replies come from.
    const D2D1_RECT_F card = D2D1::RectF(side.left + 12, side.bottom - 62, side.right - 12, side.bottom - 12);
    FillRR(dc, card, 11, th.dark ? Rgba(255, 255, 255, 0.05f) : Rgba(0, 0, 0, 0.04f));
    const D2D1_COLOR_F dot = demo_ ? Rgba(255, 159, 10) : Rgba(52, 199, 89);
    FillCircle(dc, card.left + 16, card.top + 17, 4, dot);
    Text(dc, demo_ ? L"Demo mode" : L"API connected", D2D1::RectF(card.left + 28, card.top + 6, card.right - 8, card.top + 28), 12.5f,
         th.text, kLeft, DWRITE_FONT_WEIGHT_MEDIUM);
    Text(dc, demo_ ? L"Add your API in macchat_api.cpp" : L"Replies come from your backend",
         D2D1::RectF(card.left + 12, card.top + 26, card.right - 8, card.bottom - 6), 11.0f, th.text3);
}

void ChatWindow::DrawTitle(ID2D1DeviceContext* dc, const D2D1_RECT_F& r) {
    const auto& th = Th();
    const Session& s = Cur();
    const float x = r.left + 26;
    Text(dc, s.title, D2D1::RectF(x, r.top + 4, r.right - 200, r.bottom), 15.0f, th.text, kLeft, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    const float tw = std::min(Measure(s.title, 15.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD).width, r.right - 200 - x);
    if (demo_) {
        const D2D1_RECT_F pill = D2D1::RectF(x + tw + 10, r.top + 19, x + tw + 56, r.top + 39);
        FillRR(dc, pill, 10, Alpha(Rgba(255, 159, 10), th.dark ? 0.22f : 0.18f));
        Text(dc, L"Demo", pill, 11.0f, th.dark ? Rgba(255, 190, 90) : Rgba(178, 100, 0), kCenter, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    }
    // On the right: how much of the model's context this chat fills, as a ring that fills up.
    const macchat::ModelInfo* m = Model(s);
    const int window = m ? m->contextWindow : 0;
    bool compacting = false;
    if (!s.turns.empty() && s.turns.back().streaming)
        for (const Block& b : s.turns.back().blocks) compacting = compacting || (b.kind == Block::Tool && b.title.rfind(L"Compacted", 0) == 0);
    const float cy = r.top + 4 + (r.bottom - r.top - 4) / 2;
    if (window > 0 && (s.ctxUsed > 0 || compacting)) {
        const float frac = mc::Clamp(static_cast<float>(s.ctxUsed) / window, 0, 1);
        const float shown = Step(ctxS_, frac, 14.0f);
        const D2D1_COLOR_F col = frac >= 0.9f ? th.danger : frac >= 0.75f ? Rgba(255, 159, 10) : th.accent;
        const float rx = r.right - 32;
        ArcStroke(dc, rx, cy, 7, 0, 360, Alpha(th.text3, 0.35f), 2.4f);
        if (shown > 0.003f) ArcStroke(dc, rx, cy, 7, 90, 90 - 360 * std::max(0.02f, shown), col, 2.4f);
        std::wstring label;
        if (compacting) label = L"Compacting…";
        else {
            label = Tokens(s.ctxUsed) + L" of " + Tokens(window) + L" context";
            if (frac >= 0.85f) label = L"Compacts soon · " + label;
            else if (s.compacted) label = L"Compacted · " + label;
        }
        Text(dc, label, D2D1::RectF(r.right - 330, r.top + 4, rx - 14, r.bottom), 12.0f, frac >= 0.85f ? col : th.text3, kRight);
    } else if (!s.turns.empty()) {
        const std::wstring info = std::to_wstring(s.turns.size()) + (s.turns.size() == 1 ? L" message" : L" messages");
        Text(dc, info, D2D1::RectF(r.right - 220, r.top + 4, r.right - 24, r.bottom), 12.0f, th.text3, kRight);
    }
    dc->FillRectangle(D2D1::RectF(r.left, r.bottom - 1, r.right, r.bottom), Gfx::Get().Brush(Alpha(th.separator, 0.6f)));
}

void ChatWindow::DrawEmpty(ID2D1DeviceContext* dc, const D2D1_RECT_F& r) {
    const auto& th = Th();
    // Everything rises in, one part after another.
    const double since = FrameTime() - std::max(openedAt_, Cur().born);
    auto rise = [&](float delay) {
        const float t = mc::Clamp(static_cast<float>((since - delay) / 0.45), 0, 1);
        if (t < 1) moving_ = true;
        return mc::EaseOutCubic(t);
    };
    const float cx = (r.left + r.right) / 2;
    const float cy = (r.top + r.bottom) / 2 - 40;

    float a = rise(0.0f);
    g_alpha = a;
    {
        const float rr = 30 * (0.8f + 0.2f * a);
        const float oy = (1 - a) * 12;
        glass::Glass::DrawShadow(dc, D2D1::RectF(cx - rr, cy - 70 - rr + oy, cx + rr, cy - 70 + rr + oy), rr, 14, 0.3f * a);
        auto brush = Gradient(dc, D2D1::Point2F(cx - rr, cy - 70 - rr), D2D1::Point2F(cx + rr, cy - 70 + rr), C(th.accent), C(Rgba(175, 82, 222)));
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy - 70 + oy), rr, rr), brush.Get());
        GSpark(dc, cx, cy - 70 + oy, rr * 0.55f, C(Rgba(255, 255, 255)));
        GSpark(dc, cx + rr * 0.42f, cy - 70 - rr * 0.38f + oy, rr * 0.17f, C(Rgba(255, 255, 255, 0.85f)));
    }
    a = rise(0.08f);
    g_alpha = a;
    Text(dc, L"What can I help with?", D2D1::RectF(r.left, cy - 26 + (1 - a) * 10, r.right, cy + 8 + (1 - a) * 10), 24.0f, C(th.text), kCenter,
         DWRITE_FONT_WEIGHT_SEMI_BOLD, false, true);
    a = rise(0.14f);
    g_alpha = a;
    Text(dc, demo_ ? L"Demo mode: replies are a recording until an API is added in macchat_api.cpp."
                   : L"MacChat shows its thinking, commands and file edits as it works.",
         D2D1::RectF(r.left + 20, cy + 12 + (1 - a) * 8, r.right - 20, cy + 34 + (1 - a) * 8), 13.0f, C(th.text2), kCenter);

    // Suggestions, two by two.
    const float cw = std::min(300.0f, (r.right - r.left - 100) / 2), ch = 58, gap = 10;
    for (int i = 0; i < 4; ++i) {
        a = rise(0.2f + i * 0.05f);
        g_alpha = a;
        const float x = cx - cw - gap / 2 + (i % 2) * (cw + gap);
        const float y = cy + 58 + (i / 2) * (ch + gap) + (1 - a) * 14;
        const D2D1_RECT_F c = D2D1::RectF(x, y, x + cw, y + ch);
        const bool hot = HitArea(kIdChip0 + i, c);
        const float h = Anim(kIdChip0 + i, hot ? 1.0f : 0.0f, 16.0f);
        FillRR(dc, c, 12, C(th.dark ? Rgba(255, 255, 255, 0.05f + 0.05f * h) : Rgba(255, 255, 255, 0.45f + 0.3f * h)));
        StrokeRR(dc, Inset(c, 0.5f, 0.5f), 12, C(Alpha(th.separator, 0.8f + h)), 1);
        Text(dc, kChips[i][1], D2D1::RectF(c.left + 14, c.top + 8, c.right - 10, c.top + 24), 11.0f, C(th.text3), kLeft, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        Text(dc, kChips[i][0], D2D1::RectF(c.left + 14, c.top + 26, c.right - 10, c.bottom - 8), 13.0f, C(th.text));
    }
    g_alpha = 1;
}

float ChatWindow::DrawTurn(ID2D1DeviceContext* dc, Turn& t, size_t ti, float y, float x, float w, bool draw) {
    const auto& th = Th();
    const double now = FrameTime();

    // The user's message, a bubble on the right.
    {
        const float maxW = w * 0.78f;
        if (!t.userLayout || t.userW != maxW) {
            Layout(t.userLayout, t.user, fUser_.Get(), maxW - 32);
            t.userW = maxW;
        }
        DWRITE_TEXT_METRICS m = {};
        if (t.userLayout) t.userLayout->GetMetrics(&m);
        const float bw = std::min(maxW, m.widthIncludingTrailingWhitespace + 32), bh = m.height + 20;
        const float a = mc::EaseOutCubic(mc::Clamp(static_cast<float>((now - t.born) / 0.32), 0, 1));
        if (a < 1) moving_ = true;
        const float dy = (1 - a) * 14;
        if (draw) {
            g_alpha = a;
            const D2D1_RECT_F b = D2D1::RectF(x + w - bw, y + dy, x + w, y + dy + bh);
            FillRR(dc, b, 18, C(th.dark ? Rgba(255, 255, 255, 0.10f) : Rgba(0, 0, 0, 0.06f)));
            if (t.userLayout)
                dc->DrawTextLayout(D2D1::Point2F(b.left + 16, b.top + 10), t.userLayout.Get(), Gfx::Get().Brush(C(th.text)),
                                   D2D1_DRAW_TEXT_OPTIONS_NONE);
            g_alpha = 1;
        }
        y += bh + 22;
    }

    // The reply.
    const float appear = mc::EaseOutCubic(mc::Clamp(static_cast<float>((now - t.born - 0.12) / 0.35), 0, 1));
    if (appear < 1) moving_ = true;
    g_alpha = appear;
    const float ax = x + 11, ay = y + 11 + (1 - appear) * 8;
    if (draw) {
        // Avatar: a gradient orb that breathes while the reply comes in.
        const float pulse = t.streaming ? 1.0f + 0.08f * static_cast<float>(std::sin(now * 4.2)) : 1.0f;
        const float rr = 11 * pulse;
        if (t.streaming) FillCircle(dc, ax, ay, rr + 4, C(Alpha(th.accent, 0.12f + 0.06f * static_cast<float>(std::sin(now * 4.2)))));
        ModelMark(dc, ax, ay, rr, t.modelKey); // each family of models has its own mark
        Text(dc, L"MacChat", D2D1::RectF(x + kIndent, ay - 10, x + kIndent + 70, ay + 10), 13.0f, C(th.text), kLeft, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        const float sx = x + kIndent + Measure(L"MacChat", 13.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD).width + 10;
        if (t.streaming) {
            // What it is doing right now, with a moving shine.
            std::wstring what = L"Thinking…";
            if (!t.blocks.empty()) {
                const Block& b = t.blocks.back();
                if (b.kind == Block::Text) what = L"Writing…";
                else if (b.kind == Block::Tool && b.running)
                    what = b.tool == ToolKind::Command ? L"Running a command…" : b.tool == ToolKind::Read ? L"Reading…"
                           : b.tool == ToolKind::Search ? L"Searching…" : b.tool == ToolKind::Web ? L"Browsing…" : L"Working…";
                else if (b.kind == Block::Edit) what = L"Editing…";
                else if (b.kind == Block::Todos) what = L"Planning…";
                else if (b.kind == Block::Thinking && !b.running) what = L"Working…";
            }
            Shimmer(dc, what + L"  " + Seconds(now - t.started).substr(0, 0), sx, ay - 9, 12.5f, th.text3);
            const std::wstring el = std::to_wstring(static_cast<int>(now - t.started)) + L"s";
            Text(dc, el, D2D1::RectF(x, ay - 10, x + w, ay + 10), 12.0f, C(th.text3), kRight);
        } else {
            std::wstring meta = t.model;
            if (!t.effort.empty()) meta += (meta.empty() ? L"" : L" · ") + Cap(t.effort);
            Text(dc, meta, D2D1::RectF(sx, ay - 10, x + w, ay + 10), 12.0f, C(th.text3));
        }
    }
    y += 30;

    // A finished reply with activity: one line that opens or folds all of it.
    int activity = 0;
    for (const Block& b : t.blocks) activity += IsActivity(b) ? 1 : 0;
    const float actT = Step(t.actS, (t.streaming || t.activityOpen) ? 1.0f : 0.0f, 20.0f);
    if (!t.streaming && activity > 0) {
        const D2D1_RECT_F r = D2D1::RectF(x + kIndent - 8, y, x + kIndent + 260, y + 26);
        const bool hot = HitArea(BlockId(ti, 250), r);
        if (draw) {
            const float h = Anim(BlockId(ti, 250), hot ? 1.0f : 0.0f, 18.0f);
            if (h > 0) FillRR(dc, r, 8, C(Alpha(th.hover, h)));
            const double took = std::max(0.0, t.finished - t.started);
            std::wstring label = (t.activityOpen ? L"Hide activity" : L"Show all activity") + std::wstring(L" · ") + std::to_wstring(activity) +
                                 (activity == 1 ? L" step" : L" steps") + L" · " + Seconds(took);
            GChevron(dc, D2D1::RectF(r.left + 8, y + 7, r.left + 20, y + 19), C(th.text2), t.activityOpen ? 1 : 0);
            Text(dc, label, D2D1::RectF(r.left + 26, r.top, r.right, r.bottom), 12.5f, C(th.text2), kLeft, DWRITE_FONT_WEIGHT_MEDIUM);
        }
        y += 30;
    }

    // Blocks, in the order they happened.
    for (size_t bi = 0; bi < t.blocks.size() && bi < 250; ++bi) {
        Block& b = t.blocks[bi];
        const bool act = IsActivity(b);
        const float vis = act ? actT : 1.0f;
        if (act && vis < 0.002f) continue;
        y = DrawBlock(dc, t, b, static_cast<int>(bi), y, x + kIndent, w - kIndent, draw && vis > 0.002f);
    }

    // Footer: copy and what the reply cost.
    if (!t.streaming) {
        g_alpha = appear;
        const float fy = y + 2;
        const bool copyFailed = now - t.copiedAt < 1.5 && !t.copyOk;
        const D2D1_RECT_F cr = D2D1::RectF(x + kIndent - 8, fy, x + kIndent + (copyFailed ? 118 : 70), fy + 26);
        const bool hot = HitArea(BlockId(ti, 251), cr);
        if (draw) {
            const float h = Anim(BlockId(ti, 251), hot ? 1.0f : 0.0f, 18.0f);
            if (h > 0) FillRR(dc, cr, 8, C(Alpha(th.hover, h)));
            const bool copied = now - t.copiedAt < 1.5;
            if (copied && t.copyOk) GCheck(dc, D2D1::RectF(cr.left + 8, fy + 6, cr.left + 22, fy + 20), C(Rgba(52, 199, 89)));
            else GCopy(dc, D2D1::RectF(cr.left + 8, fy + 6, cr.left + 22, fy + 20), C(copied ? th.danger : th.text2));
            const wchar_t* label = !copied ? L"Copy" : t.copyOk ? L"Copied" : L"Nothing copied";
            Text(dc, label, D2D1::RectF(cr.left + 28, cr.top, cr.right, cr.bottom), 12.0f, C(copied && !t.copyOk ? th.danger : th.text2));
            std::wstring meta;
            if (t.stopped) meta = L"Stopped";
            else if (t.failed) meta = L"Failed";
            if (t.inTok || t.outTok) meta += (meta.empty() ? L"" : L" · ") + Tokens(t.inTok) + L" in · " + Tokens(t.outTok) + L" out";
            Text(dc, meta, D2D1::RectF(cr.right + 10, cr.top, x + w, cr.bottom), 12.0f, C(t.stopped || t.failed ? th.danger : th.text3));
        }
        y += 30;
    }
    g_alpha = 1;
    return y + 22;
}

float ChatWindow::DrawParas(ID2D1DeviceContext* dc, Block& b, float y, float x, float w, bool draw, bool caret) {
    const auto& th = Th();
    // Text streams in smoothly whatever size the chunks arrive in.
    const float target = static_cast<float>(b.body.size());
    if (b.shown < target) {
        const float backlog = target - b.shown;
        b.shown = std::min(target, b.shown + std::max(240.0f, backlog * 7.0f) * FrameDt());
        moving_ = true;
    }
    const size_t shown = static_cast<size_t>(b.shown);
    if (shown != b.parsedShown) {
        auto fresh = Parse(b.body.substr(0, shown));
        // Keep the layouts of paragraphs that didn't change.
        for (size_t i = 0; i < fresh.size() && i < b.paras.size(); ++i)
            if (fresh[i].kind == b.paras[i].kind && fresh[i].text == b.paras[i].text) {
                fresh[i].layout = b.paras[i].layout;
                fresh[i].w = b.paras[i].w;
                fresh[i].h = b.paras[i].h;
            }
        b.paras = std::move(fresh);
        b.parsedShown = shown;
    }
    ComPtr<IDWriteFontCollection> sys;
    for (size_t i = 0; i < b.paras.size(); ++i) {
        Para& p = b.paras[i];
        const float indent = p.kind == 1 ? 18.0f : p.kind == 3 ? 14.0f : 0.0f;
        const float lw = w - indent - (p.kind == 3 ? 14 : 0);
        if (!p.layout || p.w != lw) {
            IDWriteTextFormat* f = p.kind == 2 ? fHead_.Get() : p.kind == 3 ? fMono_.Get() : fBody_.Get();
            if (Layout(p.layout, p.text.empty() ? std::wstring(L" ") : p.text, f, lw)) {
                for (auto& r : p.bold) p.layout->SetFontWeight(DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_RANGE{r.first, r.second});
                if (!p.code.empty()) {
                    if (!sys) Gfx::Get().DWrite()->GetSystemFontCollection(&sys);
                    for (auto& r : p.code) {
                        p.layout->SetFontCollection(sys.Get(), DWRITE_TEXT_RANGE{r.first, r.second});
                        p.layout->SetFontFamilyName(monoFamily_.c_str(), DWRITE_TEXT_RANGE{r.first, r.second});
                        p.layout->SetFontSize(12.5f, DWRITE_TEXT_RANGE{r.first, r.second});
                    }
                }
            }
            p.w = lw;
            DWRITE_TEXT_METRICS m = {};
            if (p.layout) p.layout->GetMetrics(&m);
            p.h = m.height;
        }
        if (p.kind == 2) y += 4;
        if (draw && p.layout) {
            if (p.kind == 3) {
                const D2D1_RECT_F panel = D2D1::RectF(x, y, x + w, y + p.h + 20);
                FillRR(dc, panel, 10, C(th.dark ? Rgba(0, 0, 0, 0.28f) : Rgba(0, 0, 0, 0.05f)));
                StrokeRR(dc, Inset(panel, 0.5f, 0.5f), 10, C(Alpha(th.separator, 0.7f)), 1);
            }
            if (p.kind == 1) FillCircle(dc, x + 6, y + 11, 2.6f, C(th.text2));
            // Inline code gets a faint plate behind it.
            for (auto& r : p.code) {
                UINT32 count = 0;
                p.layout->HitTestTextRange(r.first, r.second, 0, 0, nullptr, 0, &count);
                std::vector<DWRITE_HIT_TEST_METRICS> hm(count);
                if (count && SUCCEEDED(p.layout->HitTestTextRange(r.first, r.second, 0, 0, hm.data(), count, &count)))
                    for (const auto& h : hm)
                        FillRR(dc, D2D1::RectF(x + indent + h.left - 3, y + h.top + 1, x + indent + h.left + h.width + 3, y + h.top + h.height - 1), 4,
                               C(th.dark ? Rgba(255, 255, 255, 0.09f) : Rgba(0, 0, 0, 0.06f)));
            }
            const float ty = p.kind == 3 ? y + 10 : y;
            dc->DrawTextLayout(D2D1::Point2F(x + indent, ty), p.layout.Get(), Gfx::Get().Brush(C(p.kind == 3 ? th.text : th.text)),
                               D2D1_DRAW_TEXT_OPTIONS_NONE);
            if (caret && i + 1 == b.paras.size()) {
                // A soft pulsing dot after the last word, while the answer is still coming.
                DWRITE_HIT_TEST_METRICS hm = {};
                FLOAT cx = 0, cy = 0;
                p.layout->HitTestTextPosition(static_cast<UINT32>(p.text.size()), FALSE, &cx, &cy, &hm);
                const float pa = 0.55f + 0.45f * static_cast<float>(std::sin(FrameTime() * 6.0));
                FillCircle(dc, x + indent + cx + 6, ty + cy + hm.height * 0.55f, 4.0f, C(Alpha(th.text, pa)));
            }
        }
        y += p.h + (p.kind == 3 ? 20 : 0) + (i + 1 < b.paras.size() ? (p.kind == 1 && b.paras[i + 1].kind == 1 ? 4.0f : 10.0f) : 0.0f);
    }
    return y;
}

float ChatWindow::DrawBlock(ID2D1DeviceContext* dc, Turn& t, Block& b, int bid, float y, float x, float w, bool draw) {
    const auto& th = Th();
    const double now = FrameTime();
    const size_t ti = static_cast<size_t>(&t - &Cur().turns[0]);
    const float appear = mc::EaseOutCubic(mc::Clamp(static_cast<float>((now - b.born) / 0.32), 0, 1));
    if (appear < 1) moving_ = true;
    const bool act = IsActivity(b);
    const float vis = act ? t.actS.x : 1.0f;
    g_alpha = appear * mc::Clamp(vis * 1.4f - 0.4f, 0, 1);
    const float dy = (1 - appear) * 10;

    if (b.kind == Block::Text) {
        const bool last = &b == &t.blocks.back();
        const float top = y;
        y = DrawParas(dc, b, y + dy, x, w, draw, t.streaming && last);
        return top + (y - top - dy) + 12;
    }
    if (b.kind == Block::Error) {
        Layout(b.bodyLayout, b.body, fBody_.Get(), w - 44);
        DWRITE_TEXT_METRICS m = {};
        if (b.bodyLayout) b.bodyLayout->GetMetrics(&m);
        const D2D1_RECT_F r = D2D1::RectF(x, y + dy, x + w, y + dy + m.height + 22);
        if (draw) {
            FillRR(dc, r, 12, C(Alpha(th.danger, th.dark ? 0.16f : 0.10f)));
            StrokeRR(dc, Inset(r, 0.5f, 0.5f), 12, C(Alpha(th.danger, 0.35f)), 1);
            GInfo(dc, D2D1::RectF(r.left + 12, r.top + 12, r.left + 28, r.top + 28), C(th.danger));
            if (b.bodyLayout)
                dc->DrawTextLayout(D2D1::Point2F(r.left + 36, r.top + 11), b.bodyLayout.Get(), Gfx::Get().Brush(C(th.text)), D2D1_DRAW_TEXT_OPTIONS_NONE);
        }
        return y + (r.bottom - r.top) + 12;
    }

    // An activity row: icon, what happened, detail, and its state on the right.
    const float full0 = kRowH;
    // What opens below the row.
    float inner = 0;
    const float iw = w - 30;
    if (b.kind == Block::Thinking) {
        if (b.open && (!b.bodyLayout || b.bodyLaidLen != b.body.size() || b.bodyW != iw)) {
            Layout(b.bodyLayout, b.body, fThink_.Get(), iw - 8);
            b.bodyLaidLen = b.body.size();
            b.bodyW = iw;
        }
        if (b.bodyLayout) {
            DWRITE_TEXT_METRICS m = {};
            b.bodyLayout->GetMetrics(&m);
            inner = m.height + 12;
        }
    } else if (b.kind == Block::Tool) {
        if (b.open && (!b.bodyLayout || b.bodyLaidLen != b.body.size() || b.bodyW != iw)) {
            std::wstring out = b.body;
            while (!out.empty() && out.back() == L'\n') out.pop_back();
            if (!b.detail.empty() && b.tool == ToolKind::Command) out = L"$ " + b.detail + (out.empty() ? L"" : L"\n" + out);
            if (out.empty()) out = L"No output";
            Layout(b.bodyLayout, out, fMono_.Get(), iw - 24);
            b.bodyLaidLen = b.body.size();
            b.bodyW = iw;
        }
        if (b.bodyLayout) {
            DWRITE_TEXT_METRICS m = {};
            b.bodyLayout->GetMetrics(&m);
            inner = std::min(m.height, 220.0f) + 26;
        }
    } else if (b.kind == Block::Edit) {
        inner = std::min<size_t>(b.diff.size(), 16) * 19.0f + (b.diff.size() > 16 ? 19 : 0) + 22;
    } else if (b.kind == Block::Todos) {
        inner = b.todos.size() * 26.0f + 8;
    }
    const float openT = Step(b.openS, b.open ? 1.0f : 0.0f, 24.0f);
    const float fullH = full0 + openT * inner;
    const float h = fullH * vis;
    const D2D1_RECT_F row = D2D1::RectF(x - 8, y + dy, x + w, y + dy + kRowH);
    const int hid = BlockId(ti, bid);
    const bool hot = vis > 0.98f && HitArea(hid, row);
    if (draw) {
        dc->PushAxisAlignedClip(D2D1::RectF(x - 10, y, x + w + 2, y + h + 1), D2D1_ANTIALIAS_MODE_ALIASED);
        const float hv = Anim(hid, hot ? 1.0f : 0.0f, 18.0f);
        if (hv > 0) FillRR(dc, row, 8, C(Alpha(th.hover, hv)));
        const float cy = (row.top + row.bottom) / 2;
        const D2D1_RECT_F ib = D2D1::RectF(x, cy - 8, x + 16, cy + 8);
        const D2D1_COLOR_F ic = th.text2;
        std::wstring title, detail = b.detail;
        bool mono = true;
        switch (b.kind) {
        case Block::Thinking: {
            GBulb(dc, ib, C(ic));
            title = b.running ? L"Thinking" : L"Thought for " + Seconds(std::max(0.0, b.end - b.start));
            detail = b.running ? Short(b.body.size() > 70 ? b.body.substr(b.body.size() - 70) : b.body, 70) : L"";
            mono = false;
            break;
        }
        case Block::Tool: {
            const bool r = b.running;
            switch (b.tool) {
            case ToolKind::Command: GTerminal(dc, ib, C(ic)); title = r ? L"Running" : L"Ran"; break;
            case ToolKind::Read: GDoc(dc, ib, C(ic), false); title = r ? L"Reading" : L"Read"; break;
            case ToolKind::Search: GSearch(dc, Inset(ib, 1, 1), C(ic)); title = r ? L"Searching for" : L"Searched for"; break;
            case ToolKind::Write: GDoc(dc, ib, C(ic), true); title = r ? L"Creating" : L"Created"; break;
            case ToolKind::Edit: GPencil(dc, ib, C(ic)); title = r ? L"Editing" : L"Edited"; break;
            case ToolKind::Web: GGlobe(dc, Inset(ib, 1, 1), C(ic)); title = r ? L"Fetching" : L"Fetched"; break;
            default: GGear(dc, Inset(ib, 1, 1), C(ic)); title = r ? L"Working" : L"Done"; break;
            }
            if (!b.title.empty()) title = b.title;
            break;
        }
        case Block::Edit: GPencil(dc, ib, C(ic)); title = L"Edited"; break;
        case Block::Todos: {
            GList(dc, ib, C(ic));
            int done = 0;
            for (const auto& it : b.todos) done += it.state == 2;
            title = L"Plan";
            detail = std::to_wstring(done) + L" of " + std::to_wstring(b.todos.size()) + L" done";
            mono = false;
            break;
        }
        default: break;
        }
        // Right side: state.
        float right = row.right - 10;
        if (b.kind == Block::Edit) {
            const std::wstring add = L"+" + std::to_wstring(b.added), rem = L"−" + std::to_wstring(b.removed);
            const float rw = Measure(rem, 12.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD).width;
            Text(dc, rem, D2D1::RectF(right - rw, row.top, right, row.bottom), 12.0f, C(Rgba(255, 69, 58)), kLeft, DWRITE_FONT_WEIGHT_SEMI_BOLD);
            right -= rw + 6;
            const float aw = Measure(add, 12.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD).width;
            Text(dc, add, D2D1::RectF(right - aw, row.top, right, row.bottom), 12.0f, C(Rgba(48, 209, 88)), kLeft, DWRITE_FONT_WEIGHT_SEMI_BOLD);
            right -= aw + 10;
        } else if (b.running) {
            Spinner(dc, right - 7, cy, 6, th.text2);
            right -= 22;
        } else if (b.kind == Block::Tool) {
            const float pop = mc::EaseOutBack(mc::Clamp(static_cast<float>((now - b.end) / 0.3), 0, 1));
            if (pop < 1) moving_ = true;
            const float s = 7 * pop;
            if (b.ok) GCheck(dc, D2D1::RectF(right - 7 - s, cy - s, right - 7 + s, cy + s), C(Rgba(48, 209, 88)));
            else GClose(dc, D2D1::RectF(right - 7 - s * 0.8f, cy - s * 0.8f, right - 7 + s * 0.8f, cy + s * 0.8f), C(th.danger));
            right -= 22;
            if (!b.result.empty()) {
                const float rw = std::min(140.0f, Measure(b.result, 12.0f).width);
                Text(dc, b.result, D2D1::RectF(right - rw, row.top, right, row.bottom), 12.0f, C(th.text3), kRight);
                right -= rw + 10;
            }
        }
        // Chevron shows it opens.
        const float chx = right - 12;
        if (hot || b.open) GChevron(dc, D2D1::RectF(chx - 5, cy - 5, chx + 5, cy + 5), C(th.text3), b.open ? 1 : 0);
        right -= 18;
        // Title (with a shine while it runs) and detail.
        const float tx = x + 26;
        if (b.running && b.kind != Block::Todos) Shimmer(dc, title, tx, cy - 9, 13.0f, th.text);
        else Text(dc, title, D2D1::RectF(tx, row.top, right, row.bottom), 13.0f, C(th.text), kLeft, DWRITE_FONT_WEIGHT_MEDIUM);
        const float tw = Measure(title, 13.0f, DWRITE_FONT_WEIGHT_MEDIUM).width;
        if (!detail.empty() && tx + tw + 10 < right) {
            if (mono) {
                const D2D1_RECT_F dr = D2D1::RectF(tx + tw + 8, cy - 10, right, cy + 10);
                const float dw = std::min(dr.right - dr.left, Measure(detail, 12.0f).width + 14);
                FillRR(dc, D2D1::RectF(dr.left, dr.top, dr.left + dw, dr.bottom), 6, C(th.dark ? Rgba(255, 255, 255, 0.07f) : Rgba(0, 0, 0, 0.05f)));
                // Paths and commands keep their end visible (the file name matters most).
                Text(dc, detail, D2D1::RectF(dr.left + 7, dr.top, dr.left + dw - 6, dr.bottom), 12.0f, C(th.text2));
            } else {
                Text(dc, detail, D2D1::RectF(tx + tw + 10, row.top, right, row.bottom), 12.5f, C(th.text3));
            }
        }

        // The opened part.
        if (openT > 0.002f) {
            const float oy = row.bottom + 2;
            const float a0 = g_alpha;
            g_alpha = a0 * mc::Clamp(openT * 1.5f - 0.2f, 0, 1);
            if (b.kind == Block::Thinking && b.bodyLayout) {
                // A thin line on the left, like a quote.
                dc->FillRectangle(D2D1::RectF(x + 7, oy + 2, x + 9, oy + inner - 8), Gfx::Get().Brush(C(Alpha(th.separator, 1.4f))));
                dc->DrawTextLayout(D2D1::Point2F(x + 26, oy), b.bodyLayout.Get(), Gfx::Get().Brush(C(th.text2)), D2D1_DRAW_TEXT_OPTIONS_NONE);
            } else if (b.kind == Block::Tool && b.bodyLayout) {
                const D2D1_RECT_F panel = D2D1::RectF(x + 26, oy, x + w, oy + inner - 8);
                FillRR(dc, panel, 9, C(th.dark ? Rgba(0, 0, 0, 0.30f) : Rgba(0, 0, 0, 0.05f)));
                DWRITE_TEXT_METRICS m = {};
                b.bodyLayout->GetMetrics(&m);
                dc->PushAxisAlignedClip(Inset(panel, 1, 6), D2D1_ANTIALIAS_MODE_ALIASED);
                // Long output shows its end, where the news is.
                const float shift = std::max(0.0f, m.height - 220);
                dc->DrawTextLayout(D2D1::Point2F(panel.left + 12, panel.top + 9 - shift), b.bodyLayout.Get(), Gfx::Get().Brush(C(th.text2)),
                                   D2D1_DRAW_TEXT_OPTIONS_NONE);
                dc->PopAxisAlignedClip();
            } else if (b.kind == Block::Edit) {
                const D2D1_RECT_F panel = D2D1::RectF(x + 26, oy, x + w, oy + inner - 8);
                FillRR(dc, panel, 9, C(th.dark ? Rgba(0, 0, 0, 0.30f) : Rgba(0, 0, 0, 0.05f)));
                dc->PushAxisAlignedClip(Inset(panel, 0, 4), D2D1_ANTIALIAS_MODE_ALIASED);
                float ly = panel.top + 7;
                for (size_t i = 0; i < b.diff.size() && i < 16; ++i) {
                    const auto& d = b.diff[i];
                    if (d.kind == L'+' || d.kind == L'-')
                        dc->FillRectangle(D2D1::RectF(panel.left, ly, panel.right, ly + 19),
                                          Gfx::Get().Brush(C(d.kind == L'+' ? Rgba(48, 209, 88, th.dark ? 0.16f : 0.14f) : Rgba(255, 69, 58, th.dark ? 0.16f : 0.12f))));
                    const D2D1_COLOR_F mc0 = d.kind == L'+' ? Rgba(48, 209, 88) : d.kind == L'-' ? Rgba(255, 69, 58) : th.text3;
                    Text(dc, std::wstring(1, d.kind == L' ' ? L' ' : d.kind), D2D1::RectF(panel.left + 8, ly, panel.left + 22, ly + 19), 12.0f, C(mc0));
                    Text(dc, d.text, D2D1::RectF(panel.left + 24, ly, panel.right - 8, ly + 19), 12.0f, C(d.kind == L' ' ? th.text2 : th.text));
                    ly += 19;
                }
                if (b.diff.size() > 16)
                    Text(dc, std::to_wstring(b.diff.size() - 16) + L" more lines", D2D1::RectF(panel.left + 24, ly, panel.right, ly + 19), 12.0f, C(th.text3));
                dc->PopAxisAlignedClip();
            } else if (b.kind == Block::Todos) {
                float ly = oy;
                for (const auto& it : b.todos) {
                    const float cx = x + 34, cyy = ly + 12;
                    if (it.state == 2) {
                        FillCircle(dc, cx, cyy, 7.5f, C(th.accent));
                        GCheck(dc, D2D1::RectF(cx - 4.5f, cyy - 4.5f, cx + 4.5f, cyy + 4.5f), C(Rgba(255, 255, 255)));
                    } else if (it.state == 1 && t.streaming) {
                        Spinner(dc, cx, cyy, 6.5f, th.accent);
                    } else {
                        ArcStroke(dc, cx, cyy, 7, 0, 360, C(th.text3), 1.3f);
                    }
                    Text(dc, it.text, D2D1::RectF(cx + 16, ly, x + w, ly + 24), 13.0f, C(it.state == 2 ? th.text3 : th.text), kLeft,
                         it.state == 1 ? DWRITE_FONT_WEIGHT_MEDIUM : DWRITE_FONT_WEIGHT_NORMAL);
                    if (it.state == 2) {
                        const float sw = Measure(it.text, 13.0f).width;
                        dc->FillRectangle(D2D1::RectF(cx + 16, cyy, cx + 16 + sw, cyy + 1), Gfx::Get().Brush(C(Alpha(th.text3, 0.8f))));
                    }
                    ly += 26;
                }
            }
            g_alpha = a0;
        }
        dc->PopAxisAlignedClip();
    }
    g_alpha = 1;
    return y + h + 2 * vis;
}

void ChatWindow::DrawEffort(ID2D1DeviceContext* dc, float x, float cy) {
    const auto& th = Th();
    const macchat::ModelInfo* m = Model(Cur());
    if (!m || m->efforts.empty()) return;
    const int n = static_cast<int>(std::min<size_t>(m->efforts.size(), 10));
    float segW = 0;
    for (int i = 0; i < n; ++i) segW = std::max(segW, Measure(Cap(m->efforts[i]), 12.0f, DWRITE_FONT_WEIGHT_MEDIUM).width + 20);
    const float lw = Measure(L"Effort", 12.0f).width;
    Text(dc, L"Effort", D2D1::RectF(x, cy - 10, x + lw + 4, cy + 10), 12.0f, th.text3);
    x += lw + 8;
    const D2D1_RECT_F track = D2D1::RectF(x, cy - 13, x + segW * n + 4, cy + 13);
    FillRR(dc, track, 13, th.dark ? Rgba(255, 255, 255, 0.07f) : Rgba(0, 0, 0, 0.06f));
    const int sel = std::min(Cur().effort, n - 1);
    static Sp knob;
    const float kx = Step(knob, track.left + 2 + sel * segW, 26.0f, 0.82f);
    const D2D1_RECT_F kr = D2D1::RectF(kx, track.top + 2, kx + segW, track.bottom - 2);
    glass::Glass::DrawShadow(dc, kr, 11, 4, 0.18f);
    FillRR(dc, kr, 11, th.dark ? Rgba(99, 99, 106) : Rgba(255, 255, 255));
    for (int i = 0; i < n; ++i) {
        const D2D1_RECT_F r = D2D1::RectF(track.left + 2 + i * segW, track.top, track.left + 2 + (i + 1) * segW, track.bottom);
        HitArea(kIdEffort0 + i, r);
        // The levels get a little bar meter, like signal strength.
        Text(dc, Cap(m->efforts[i]), r, 12.0f, i == sel ? th.text : th.text2, kCenter, DWRITE_FONT_WEIGHT_MEDIUM);
    }
}

float ChatWindow::DrawComposer(ID2D1DeviceContext* dc, const D2D1_RECT_F& col, float bottom) {
    const auto& th = Th();
    const float h = sideS_.x;
    const D2D1_RECT_F card = D2D1::RectF(col.left, bottom - h, col.right, bottom);
    const bool focused = GetForegroundWindow() == hwnd_;
    glass::Glass::DrawShadow(dc, card, 20, 12, th.dark ? 0.30f : 0.14f);
    FillRR(dc, card, 20, th.dark ? Rgba(44, 44, 50, 0.92f) : Rgba(255, 255, 255, 0.92f));
    const float ring = Anim(kIdComposer, focused ? 1.0f : 0.0f, 12.0f);
    StrokeRR(dc, Inset(card, 0.5f, 0.5f), 20, Alpha(th.dark ? Rgba(255, 255, 255, 0.12f + 0.06f * ring) : Rgba(0, 0, 0, 0.10f + 0.04f * ring), 1), 1);

    // Text.
    const float textTop = card.top + 14, textBottom = card.bottom - 50;
    inputRect_ = D2D1::RectF(card.left + 16, textTop, card.right - 16, textBottom);
    HitArea(kIdComposer, D2D1::RectF(card.left, card.top, card.right, textBottom + 6));
    DWRITE_TEXT_METRICS m = {};
    if (inputLayout_) inputLayout_->GetMetrics(&m);
    // Keep the caret in view when the text is taller than the box.
    FLOAT cxp = 0, cyp = 0;
    DWRITE_HIT_TEST_METRICS hm = {};
    if (inputLayout_) inputLayout_->HitTestTextPosition(static_cast<UINT32>(std::min(caret_, input_.size())), FALSE, &cxp, &cyp, &hm);
    const float boxH = textBottom - textTop;
    if (cyp - inputScroll_ < 0) inputScroll_ = cyp;
    if (cyp + hm.height - inputScroll_ > boxH) inputScroll_ = cyp + hm.height - boxH;
    inputScroll_ = mc::Clamp(inputScroll_, 0, std::max(0.0f, m.height - boxH));
    dc->PushAxisAlignedClip(D2D1::RectF(inputRect_.left - 2, textTop - 2, inputRect_.right + 2, textBottom + 2), D2D1_ANTIALIAS_MODE_ALIASED);
    if (input_.empty()) {
        Text(dc, pipe_ ? L"MacChat is replying… press Esc or Stop to end it" : L"Ask MacChat anything",
             D2D1::RectF(inputRect_.left, textTop, inputRect_.right, textTop + 21), 14.0f, th.text3);
    } else if (inputLayout_) {
        if (selectAll_) {
            UINT32 count = 0;
            inputLayout_->HitTestTextRange(0, static_cast<UINT32>(input_.size()), 0, 0, nullptr, 0, &count);
            std::vector<DWRITE_HIT_TEST_METRICS> sel(count);
            if (count && SUCCEEDED(inputLayout_->HitTestTextRange(0, static_cast<UINT32>(input_.size()), 0, 0, sel.data(), count, &count)))
                for (const auto& s : sel)
                    FillRR(dc, D2D1::RectF(inputRect_.left + s.left, textTop + s.top - inputScroll_, inputRect_.left + s.left + s.width,
                                           textTop + s.top + s.height - inputScroll_),
                           3, Alpha(th.accent, 0.35f));
        }
        dc->DrawTextLayout(D2D1::Point2F(inputRect_.left, textTop - inputScroll_), inputLayout_.Get(), Gfx::Get().Brush(th.text),
                           D2D1_DRAW_TEXT_OPTIONS_NONE);
    }
    if (caretOn_ && focused && !selectAll_) {
        const float x = inputRect_.left + (input_.empty() ? 0 : cxp);
        const float y = textTop + (input_.empty() ? 0 : cyp) - (input_.empty() ? 0 : inputScroll_);
        FillRR(dc, D2D1::RectF(x, y + 1, x + 2, y + 20), 1, th.accent);
    }
    dc->PopAxisAlignedClip();

    // Bottom row: effort, model, send.
    const float cy = card.bottom - 24;
    DrawEffort(dc, card.left + 16, cy);
    const macchat::ModelInfo* model = Model(Cur());
    const std::wstring mname = model ? model->name : L"Model";
    const float mw = Measure(mname, 12.5f, DWRITE_FONT_WEIGHT_MEDIUM).width + 34;
    const D2D1_RECT_F mr = D2D1::RectF(card.right - 52 - mw, cy - 14, card.right - 52, cy + 14);
    const bool mhot = HitArea(kIdModel, mr);
    const float mh = Anim(kIdModel, mhot ? 1.0f : 0.0f, 18.0f);
    if (mh > 0) FillRR(dc, mr, 14, Alpha(th.hover, mh));
    Text(dc, mname, D2D1::RectF(mr.left + 12, mr.top, mr.right - 20, mr.bottom), 12.5f, th.text2, kLeft, DWRITE_FONT_WEIGHT_MEDIUM);
    GChevron(dc, D2D1::RectF(mr.right - 18, cy - 4, mr.right - 9, cy + 5), th.text3, 1);

    // Send turns into Stop while a reply comes in.
    const float sc = card.right - 30;
    const bool busy = pipe_ != nullptr;
    const bool can = busy || !input_.empty();
    const float mt = Step(sendS_, busy ? 1.0f : 0.0f, 24.0f, 0.75f);
    const bool shot = HitArea(kIdSend, D2D1::RectF(sc - 16, cy - 16, sc + 16, cy + 16));
    const float press = Pressed(kIdSend) ? 0.92f : 1.0f;
    const float r = 15 * press * (shot && can ? 1.06f : 1.0f);
    const float on = Anim(kIdSend + 50, can ? 1.0f : 0.0f, 14.0f);
    FillCircle(dc, sc, cy, r, busy ? (th.dark ? Rgba(255, 255, 255) : Rgba(28, 28, 30))
                                   : (on > 0 ? Alpha(th.accent, 0.35f + 0.65f * on) : Alpha(th.text3, 0.35f)));
    if (mt < 0.99f) {
        g_alpha = 1 - mt;
        GArrowUp(dc, sc, cy, 12 * (1 - 0.3f * mt), C(Rgba(255, 255, 255, on > 0 ? 1.0f : 0.7f)));
    }
    if (mt > 0.01f) {
        g_alpha = mt;
        const float q = 5.2f * (0.6f + 0.4f * mt);
        FillRR(dc, D2D1::RectF(sc - q, cy - q, sc + q, cy + q), 2, C(th.dark ? Rgba(28, 28, 30) : Rgba(255, 255, 255)));
    }
    g_alpha = 1;
    return h;
}
