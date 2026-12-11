// MacChat: a Mac-style AI chat window, drawn on MacClone's glass.
//
// The window shows the whole reply as it happens: the model's thinking, each tool call (commands,
// file reads, searches, web), file edits with their diff, the to-do plan, and the answer streaming
// in. Activity rows open and close, and "Show all activity" folds a finished reply down to its
// answer. Model and effort are picked in the window.
//
// The window has no AI of its own: it talks only to the functions in macchat_api.h, which are
// empty until an API is added in macchat_api.cpp. Until then it runs in Demo mode.
#pragma once
#include "app.h"
#include "macchat_api.h"

#include <memory>
#include <mutex>

class ChatWindow : public ImmSurface {
public:
    ChatWindow();
    ~ChatWindow() override;
    bool Create();
    void Open();
    void Close();
    bool IsOpen() const { return Visible() && !Closing(); }

    // Tests: replays the demo reply at once, stopping after `events` events (-1: all), so a
    // snapshot can show a reply part way through or finished. expand opens every activity row.
    // events = -2 stops while the demo's command is printing its output.
    void TestReplay(const std::wstring& prompt, int events, bool expand);
    // Tests: sends a message the way the Send button does (the reply comes from a worker thread).
    void TestSend(const std::wstring& text) { Send(text); }
    // Tests: counts of what the last reply holds.
    struct Stats {
        int thinking = 0, tools = 0, edits = 0, todos = 0, textChars = 0, errors = 0;
        bool streaming = false, done = false;
    };
    Stats LastReplyStats() const;
    bool Demo() const { return demo_; }
    // Where chats are kept between runs (one file each). Empty: chats are not kept (tests).
    void SetStoreDir(const std::wstring& dir) { storeDir_ = dir; }
    // Tests: saves the open chat to `dir`, reads it back and compares. Empty string: they match.
    std::wstring TestSaveLoad(const std::wstring& dir);
    // Tests and snapshots: fills the chat list with a few made-up chats (two pinned, older days).
    void TestFillList();
    int ChatCount() const { return static_cast<int>(sessions_.size()); }
    // Tests: renames the open chat by typing, the way the list's Rename does. True when it took.
    bool TestRename(const std::wstring& name);

protected:
    void DropCaches() override { cache_ = glass::Cache(); }
    void DrawUI(ID2D1DeviceContext* dc) override;
    void OnClick(int id) override;
    void OnRightClick(int id) override;
    bool OnKey(WPARAM vk) override;
    void OnChar(wchar_t c) override;
    void OnWheel(float notches) override;
    bool ExtraAnimating() override;
    LRESULT HandleMore(UINT m, WPARAM w, LPARAM l) override;
    bool DragsWindow(float x, float y) override;
    void OnWindowMoved() override;

public:
    // A spring-driven value (position x, speed v).
    struct Sp {
        float x = 0, v = 0;
        bool set = false;
    };
    // A paragraph of an answer: plain text, a bullet, a heading or a code block.
    struct Para {
        int kind = 0; // 0 text, 1 bullet, 2 heading, 3 code
        std::wstring text;
        std::vector<std::pair<UINT32, UINT32>> bold, code; // ranges (start, length)
        ComPtr<IDWriteTextLayout> layout;
        float w = -1, h = 0;
    };
    struct Block {
        enum Kind { Thinking, Text, Tool, Edit, Todos, Error } kind = Text;
        std::wstring id, title, detail, body, result;
        macchat::ToolKind tool = macchat::ToolKind::Other;
        bool running = true, ok = true;
        int added = 0, removed = 0;
        std::vector<macchat::DiffLine> diff;
        std::vector<macchat::TodoItem> todos;
        double born = 0, start = 0, end = 0;
        bool open = false;
        Sp openS, hS;
        float shown = 0; // characters revealed so far (streaming text)
        std::vector<Para> paras;
        size_t parsedShown = static_cast<size_t>(-1);
        ComPtr<IDWriteTextLayout> bodyLayout;
        size_t bodyLaidLen = static_cast<size_t>(-1);
        float bodyW = -1;
    };
    struct Turn {
        std::wstring user;
        ComPtr<IDWriteTextLayout> userLayout;
        float userW = -1;
        std::vector<Block> blocks;
        bool streaming = false, stopped = false, failed = false;
        double started = 0, finished = 0, born = 0;
        bool activityOpen = true;
        Sp actS;
        int inTok = 0, outTok = 0;
        double copiedAt = -10;
        bool copyOk = false;
        std::wstring model, effort;
        std::wstring modelKey; // the model's id and name, for its icon
    };
    struct Session {
        std::wstring id, title;
        std::vector<Turn> turns;
        int model = 0, effort = 1;
        SYSTEMTIME when = {};
        double born = 0;
        bool pinned = false;
        uint64_t updated = 0;     // FILETIME (UTC) of the last message; orders the list
        int ctxUsed = 0;          // tokens of the model's context the chat fills (from the last reply)
        bool compacted = false;   // the backend summarized the chat to make room
        bool saved = false;       // has a file in the chats folder
    };

private:
    // The worker thread's events reach the window through this.
    struct Pipe {
        std::mutex m;
        std::vector<macchat::Event> q;
        HWND hwnd = nullptr;
        std::atomic<bool> stop{false};
        bool sawEnd = false;
        Session* session = nullptr;
        size_t turn = 0;
    };

    void NewChat();
    void Send(const std::wstring& text);
    void StopReply();
    void Drain();
    void Apply(Session& s, Turn& t, const macchat::Event& e);
    void Finish(Turn& t, bool stopped, bool failed);
    void OpenModelMenu();
    // The chat list: kept in files, ordered pinned first then newest, renamed in place.
    void LoadChats();
    void SaveChat(Session& s);
    void ForgetChat(const Session& s);
    void SortChats();
    void OpenChatMenu(size_t i);
    void DeleteChat(size_t i);
    void StartRename(size_t i);
    void EndRename(bool keep);
    bool RenameKey(WPARAM vk);
    void ChooseBackend();
    bool CopyText(const std::wstring& s);
    std::wstring FinalText(const Turn& t) const;
    std::wstring CopyableText(const Turn& t) const;
    Session& Cur() { return *sessions_[cur_]; }
    const macchat::ModelInfo* Model(const Session& s) const;

    // Drawing.
    void EnsureFormats();
    float Step(Sp& s, float target, float omega = 22.0f, float zeta = 1.0f);
    void DrawSidebar(ID2D1DeviceContext* dc, const D2D1_RECT_F& side);
    void DrawTitle(ID2D1DeviceContext* dc, const D2D1_RECT_F& r);
    void DrawEmpty(ID2D1DeviceContext* dc, const D2D1_RECT_F& r);
    float DrawTurn(ID2D1DeviceContext* dc, Turn& t, size_t ti, float y, float x, float w, bool draw);
    float DrawBlock(ID2D1DeviceContext* dc, Turn& t, Block& b, int bid, float y, float x, float w, bool draw);
    float DrawParas(ID2D1DeviceContext* dc, Block& b, float y, float x, float w, bool draw, bool caret);
    float DrawComposer(ID2D1DeviceContext* dc, const D2D1_RECT_F& col, float bottom);
    void DrawEffort(ID2D1DeviceContext* dc, float x, float cy);
    void Shimmer(ID2D1DeviceContext* dc, const std::wstring& s, float x, float y, float px, D2D1_COLOR_F base);
    void Spinner(ID2D1DeviceContext* dc, float cx, float cy, float r, D2D1_COLOR_F c);
    IDWriteTextLayout* Layout(ComPtr<IDWriteTextLayout>& slot, const std::wstring& s, IDWriteTextFormat* f, float w);

    // Composer editing.
    void Insert(const std::wstring& s);
    void Backspace(bool word);
    void DeleteFwd();
    void ResetCaret();

    std::wstring storeDir_;
    int renaming_ = -1; // the chat whose name is being edited
    std::wstring renameText_;
    bool renameAll_ = false;
    float sideScroll_ = 0, sideScrollTarget_ = 0, sideContentH_ = 0, sideViewH_ = 0;
    Sp sideScrollS_, sideSelS_, ctxS_;

    std::vector<macchat::ModelInfo> models_;
    bool demo_ = true;
    std::vector<std::unique_ptr<Session>> sessions_;
    size_t cur_ = 0;
    int chatCounter_ = 0;
    std::shared_ptr<Pipe> pipe_;

    // Composer.
    std::wstring input_;
    size_t caret_ = 0;
    bool selectAll_ = false;
    bool caretOn_ = true;
    ComPtr<IDWriteTextLayout> inputLayout_;
    std::wstring inputLaid_;
    float inputW_ = -1;
    D2D1_RECT_F inputRect_ = {};
    float inputScroll_ = 0;

    // Scrolling of the conversation.
    float scroll_ = 0, scrollTarget_ = 0, contentH_ = 0, viewH_ = 0;
    bool follow_ = true;
    double scrolledAt_ = -10;
    Sp scrollS_, sendS_, effortS_, emptyS_, sideS_;
    D2D1_RECT_F msgRect_ = {};

    bool moving_ = false;
    double openedAt_ = 0;
    glass::Cache cache_;

    // Text formats (rebuilt when the interface font changes).
    std::wstring fontFor_;
    ComPtr<IDWriteTextFormat> fBody_, fHead_, fMono_, fSmall_, fThink_, fUser_;
    std::wstring monoFamily_;
    ComPtr<ID2D1LinearGradientBrush> shimmer_;
    uint64_t shimmerGen_ = ~0ull;
};
