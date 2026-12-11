// MacChat <-> your AI backend.
//
// MacChat (chat.cpp) is only the window: it draws the conversation, the activity (thinking,
// commands, file edits, to-dos), the model picker and the effort control. It never talks to a
// network. Everything it needs from an AI comes through the three functions below, which live in
// macchat_api.cpp, which connects it to opencode.
//
// How a reply flows:
//   1. The user presses Send. MacChat builds a Request (the whole conversation so far, the chosen
//      model and effort) and calls Reply() on a worker thread of its own, so Reply() may block
//      (HTTP calls, streaming reads, sleeps) without freezing anything.
//   2. Reply() reports what happens by calling emit(Event) as often as it likes, from that same
//      thread or any other. emit() is thread-safe and returns at once; MacChat animates each
//      event as it arrives (text streams in letter by letter, tools spin, edits show a diff...).
//   3. Reply() ends with Event::Done (or Event::Error). MacChat adds Done itself if Reply()
//      returns without one.
//   4. When the user presses Stop, `stop` turns true and Stop() is called on the window's thread:
//      end Reply() soon (MacChat already shows the reply as stopped and ignores later events).
//
// While Configured() returns false, MacChat runs in Demo mode (macchat_demo.cpp): it plays a
// recorded sample conversation so the window can be tried and screenshotted, and shows a "Demo"
// badge so nobody mistakes it for a real answer.
#pragma once
#include <atomic>
#include <functional>
#include <string>
#include <vector>

namespace macchat {

enum class Role { User, Assistant };

struct ChatMessage {
    Role role = Role::User;
    std::wstring text; // for the assistant: its final answer text (activity is not repeated)
};

// One entry of the model picker.
struct ModelInfo {
    std::wstring id;                  // sent back to you in Request::model
    std::wstring name;                // shown in the picker, e.g. L"Sonnet"
    std::wstring provider;            // small grey text under the name, e.g. L"OpenRouter"
    std::vector<std::wstring> efforts; // effort levels this model takes, e.g. {L"low", L"medium", L"high", L"max"}
                                      // (empty: the effort control is hidden for this model)
    int defaultEffort = 1;            // index into efforts
    int contextWindow = 0;            // tokens the model can keep in mind at once (0: unknown, no meter)
};

// What a tool call is about; picks its icon and wording.
enum class ToolKind {
    Command, // ran a shell command (detail = the command line)
    Read,    // read a file (detail = path)
    Search,  // searched files or code (detail = the query)
    Edit,    // changed a file (prefer Event::FileEdit, which also carries the diff)
    Write,   // created a file (detail = path)
    Web,     // fetched a page or searched the web (detail = URL or query)
    Other,   // anything else (title says what)
};

struct DiffLine {
    wchar_t kind = L' '; // L'+' added, L'-' removed, L' ' unchanged context
    std::wstring text;
};

struct TodoItem {
    std::wstring text;
    int state = 0; // 0 to do, 1 in progress, 2 done
};

enum class EventType {
    ThinkingDelta, // text: more of the model's reasoning (shown in a collapsible "Thinking" row)
    ThinkingEnd,   // the reasoning is finished ("Thought for 4s")
    TextDelta,     // text: more of the answer (streams into the reply)
    ToolStart,     // id, tool, title, detail: a tool call began (shows a spinner)
    ToolOutput,    // id, text: more output of that call (shown when the row is opened)
    ToolEnd,       // id, ok, text (optional short result): the call finished
    FileEdit,      // id, detail = path, added, removed, diff: a file was changed
    Todos,         // todos: the current plan (replaces the previous list)
    Compacted,     // the backend summarized the conversation to make room (MacChat shows a note)
    Error,         // text: something failed; ends the reply
    Done,          // the reply is complete; inputTokens / outputTokens / contextTokens optional
};

struct Event {
    EventType type = EventType::TextDelta;
    std::wstring id;     // ties ToolStart / ToolOutput / ToolEnd / FileEdit together
    ToolKind tool = ToolKind::Other;
    std::wstring title;  // e.g. L"Run tests"; empty: MacChat picks one from the tool kind
    std::wstring detail; // command line, path, query or URL
    std::wstring text;   // delta text, tool output, short result or error message
    bool ok = true;      // ToolEnd: false shows the call as failed
    int added = 0, removed = 0;
    std::vector<DiffLine> diff;
    std::vector<TodoItem> todos;
    int inputTokens = 0, outputTokens = 0;
    int contextTokens = 0; // Done: how much of the model's context the conversation now fills
};

// Thread-safe; returns at once.
using EventSink = std::function<void(const Event&)>;

struct Request {
    std::wstring chatId;               // stays the same for the whole conversation
    std::wstring model;                // ModelInfo::id
    std::wstring effort;               // one of ModelInfo::efforts, or empty
    std::vector<ChatMessage> history;  // oldest first; the last one is the user's new message
};

// ---- Implemented in macchat_api.cpp (yours) ---------------------------------------------------

// True once your backend is set up. While false, MacChat uses Demo mode.
bool Configured();
// The models for the picker. Called on the window's thread when MacChat opens; keep it quick.
std::vector<ModelInfo> Models();
// Produces one reply. Runs on a worker thread; may block. See the flow above.
void Reply(const Request& request, const EventSink& emit, const std::atomic<bool>& stop);
// The user pressed Stop (window's thread). Cancel a running request here if you need to.
void Stop();
// The program MacChat runs for replies (opencode), as picked with "Choose opencode…" in the model
// menu; empty: look for it. BackendPath() says which program would be used now (empty: none found).
void SetBackendPath(const std::wstring& path);
std::wstring BackendPath();
// The backend's own id for a chat (opencode's session id), so a chat MacChat saved can carry on
// where it left off after MacClone restarts. Empty: none yet.
std::wstring BackendSession(const std::wstring& chatId);
void SetBackendSession(const std::wstring& chatId, const std::wstring& backendId);

// ---- Demo mode (macchat_demo.cpp) --------------------------------------------------------------
std::vector<ModelInfo> DemoModels();
void DemoReply(const Request& request, const EventSink& emit, const std::atomic<bool>& stop);
// Tests: the demo on the calling thread plays with no pauses.
void DemoInstant(bool on);

} // namespace macchat
