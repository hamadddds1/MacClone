// MacChat's Demo mode: a recorded sample reply, played back with realistic timing, so the window
// (thinking, tools, file edits, to-dos, streaming text) can be tried before a real API is added in
// macchat_api.cpp. Nothing here leaves the computer.
#include "macchat_api.h"

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <thread>

namespace macchat {

std::vector<ModelInfo> DemoModels() {
    std::vector<ModelInfo> m(3);
    m[0].id = L"demo-fast";
    m[0].name = L"Swift";
    m[0].provider = L"Demo model";
    m[0].efforts = {L"low", L"medium", L"high"};
    m[0].defaultEffort = 0;
    m[0].contextWindow = 128000;
    m[1].id = L"demo-balanced";
    m[1].name = L"Balanced";
    m[1].provider = L"Demo model";
    m[1].efforts = {L"low", L"medium", L"high", L"max"};
    m[1].defaultEffort = 1;
    m[1].contextWindow = 200000;
    m[2].id = L"demo-deep";
    m[2].name = L"Deep Think";
    m[2].provider = L"Demo model";
    m[2].efforts = {L"low", L"medium", L"high", L"max"};
    m[2].defaultEffort = 2;
    m[2].contextWindow = 200000;
    return m;
}

namespace {
thread_local bool t_instant = false; // tests: no pauses on this thread
} // namespace

void DemoInstant(bool on) { t_instant = on; }

namespace {

// Sleeps in small steps so Stop takes effect at once. Returns false when stopped.
bool Wait(const std::atomic<bool>& stop, int ms) {
    if (t_instant) return !stop;
    for (int t = 0; t < ms; t += 15) {
        if (stop) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }
    return !stop;
}

// Streams text a few characters at a time, the way an API's chunks arrive.
bool Stream(const EventSink& emit, const std::atomic<bool>& stop, EventType type, const std::wstring& text, int msPerChunk) {
    size_t i = 0;
    unsigned seed = 7;
    while (i < text.size()) {
        seed = seed * 1103515245u + 12345u;
        size_t n = 2 + (seed >> 16) % 5;
        // Keep words whole where possible.
        while (i + n < text.size() && text[i + n] != L' ' && text[i + n] != L'\n' && n < 9) ++n;
        Event e;
        e.type = type;
        e.text = text.substr(i, n);
        emit(e);
        i += n;
        if (!Wait(stop, msPerChunk)) return false;
    }
    return true;
}

void Tool(const EventSink& emit, const std::wstring& id, ToolKind kind, const std::wstring& title, const std::wstring& detail) {
    Event e;
    e.type = EventType::ToolStart;
    e.id = id;
    e.tool = kind;
    e.title = title;
    e.detail = detail;
    emit(e);
}

void ToolOut(const EventSink& emit, const std::wstring& id, const std::wstring& text) {
    Event e;
    e.type = EventType::ToolOutput;
    e.id = id;
    e.text = text;
    emit(e);
}

void ToolEnd(const EventSink& emit, const std::wstring& id, bool ok, const std::wstring& result) {
    Event e;
    e.type = EventType::ToolEnd;
    e.id = id;
    e.ok = ok;
    e.text = result;
    emit(e);
}

void Todos(const EventSink& emit, int done, int doing) {
    Event e;
    e.type = EventType::Todos;
    const wchar_t* items[] = {L"Read the settings code", L"Find what draws the square corners", L"Round the window region",
                              L"Build and run the tests"};
    for (int i = 0; i < 4; ++i) e.todos.push_back(TodoItem{items[i], i < done ? 2 : (i == doing ? 1 : 0)});
    emit(e);
}

} // namespace

void DemoReply(const Request& request, const EventSink& emit, const std::atomic<bool>& stop) {
    const std::wstring& q = request.history.empty() ? std::wstring() : request.history.back().text;
    const bool deep = request.effort == L"high" || request.effort == L"max";

    // A short question gets a short answer; anything else gets the full coding walkthrough.
    if (q.size() < 18 && q.find(L'?') == std::wstring::npos) {
        if (!Stream(emit, stop, EventType::ThinkingDelta, L"A quick greeting. I'll answer briefly and offer help.", 28)) return;
        Event e;
        e.type = EventType::ThinkingEnd;
        emit(e);
        if (!Wait(stop, 200)) return;
        if (!Stream(emit, stop, EventType::TextDelta,
                    L"Hi! I'm running in **Demo mode**, so this answer is a recording. Once an API is added in "
                    L"`macchat_api.cpp`, real replies show up here the same way: thinking, tools, file edits and text.",
                    32))
            return;
        Event d;
        d.type = EventType::Done;
        emit(d);
        return;
    }

    if (!Stream(emit, stop, EventType::ThinkingDelta,
                L"The user wants the square corners gone. Rounded panels that still show dark square corners usually "
                L"mean the window is clipped to a rectangle while the shadow is drawn outside the rounded shape. "
                L"I'll check how the window region is set, then make it follow the rounded panel and its shadow." +
                    std::wstring(deep ? L" With high effort I'll also check every popup, not only Settings." : L""),
                30))
        return;
    {
        Event e;
        e.type = EventType::ThinkingEnd;
        emit(e);
    }
    Todos(emit, 0, 0);
    if (!Wait(stop, 350)) return;

    Tool(emit, L"t1", ToolKind::Search, L"", L"SetWindowRgn");
    if (!Wait(stop, 700)) return;
    ToolOut(emit, L"t1", L"src/gfx.cpp:412    SetWindowRgn(hwnd_, rgn, TRUE);\nsrc/gfx.cpp:398    HRGN rgn = CreateRectRgnIndirect(&r);");
    ToolEnd(emit, L"t1", true, L"2 matches");
    if (!Wait(stop, 250)) return;

    Tool(emit, L"t2", ToolKind::Read, L"", L"src/gfx.cpp");
    if (!Wait(stop, 600)) return;
    ToolOut(emit, L"t2", L"void Surface::SetHitRects(const std::vector<RECT>& rects) {\n    HRGN rgn = CreateRectRgnIndirect(&rects[0]);\n    ...");
    ToolEnd(emit, L"t2", true, L"1,012 lines");
    Todos(emit, 1, 1);
    if (!Wait(stop, 300)) return;

    if (!Stream(emit, stop, EventType::TextDelta,
                L"Found it: every popup clips itself to a **plain rectangle**, so the soft shadow outside the rounded "
                L"panel shows up as square corners. I'll make the region follow the rounded shape.\n\n",
                26))
        return;

    {
        Event e;
        e.type = EventType::FileEdit;
        e.id = L"t3";
        e.detail = L"src/gfx.cpp";
        e.added = 6;
        e.removed = 2;
        e.diff = {{L' ', L"void Surface::SetHitShapes(const std::vector<HitShape>& shapes) {"},
                  {L'-', L"    HRGN rgn = CreateRectRgnIndirect(&shapes[0].r);"},
                  {L'-', L"    SetWindowRgn(hwnd_, rgn, TRUE);"},
                  {L'+', L"    const float grow = s.shadow + 1;"},
                  {L'+', L"    HRGN rgn = CreateRoundRectRgn(l - grow, t + oy - grow,"},
                  {L'+', L"                                  r + grow + 1, b + oy + grow + 1,"},
                  {L'+', L"                                  d, d);"},
                  {L'+', L"    SetWindowRgn(hwnd_, rgn, TRUE);"},
                  {L'+', L"    shapes_ = shapes;"},
                  {L' ', L"}"}};
        if (!Wait(stop, 500)) return;
        emit(e);
    }
    Todos(emit, 3, 3);
    if (!Wait(stop, 300)) return;

    Tool(emit, L"t4", ToolKind::Command, L"Build and test", L"./build-mingw.sh && MacClone.exe --selftest");
    const wchar_t* lines[] = {L"compiling 27 files…\n", L"built build/MacClone.exe\n", L"built build/MacCloneSetup.exe\n",
                              L"self-test: 18 passed, 0 failed\n"};
    for (const wchar_t* l : lines) {
        if (!Wait(stop, 520)) return;
        ToolOut(emit, L"t4", l);
    }
    ToolEnd(emit, L"t4", true, L"18 passed");
    Todos(emit, 4, -1);
    if (!Wait(stop, 300)) return;

    if (!Stream(emit, stop, EventType::TextDelta,
                L"Done. The corners are rounded everywhere now:\n\n"
                L"- **Windows** clip to the rounded panel plus its shadow\n"
                L"- **Shadows** fade to nothing at that edge, so no square shows\n"
                L"- **Clicks** on the shadow pass through to the window below\n\n"
                L"```\nCreateRoundRectRgn(l - grow, t - grow, r + grow, b + grow, d, d)\n```\n\n"
                L"The build and all 18 self-tests pass.",
                24))
        return;
    Event d;
    d.type = EventType::Done;
    d.inputTokens = 18240;
    d.outputTokens = 1312;
    d.contextTokens = 19552;
    emit(d);
}

} // namespace macchat
