// MacChat -> opencode.
//
// Reply() runs:  opencode run --format json [--session <id>] [--model <model>] "<prompt>"
// in the project folder and parses opencode's JSON events on stdout into MacChat Event values
// (thinking, text, tools, done). The session id from the first reply is reused for the rest of
// the chat, so opencode keeps the conversation.
//
// Settings (environment variables, all optional):
//   MACCHAT_OPENCODE     full path to opencode.exe (default: opencode.exe found on PATH)
//   MACCHAT_PROJECT_DIR  folder opencode works in (default: MacClone's current folder)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "macchat_api.h"
#include <windows.h>
#include <string>
#include <map>
#include <mutex>
#include <chrono>
#include <thread>
#include <vector>

namespace macchat {
namespace {

std::mutex g_mu;
std::map<std::wstring, std::wstring> g_sessions; // chatId -> opencode sessionID
HANDLE g_proc = nullptr;

std::wstring Env(const wchar_t* name, const std::wstring& fallback) {
    wchar_t buf[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(name, buf, MAX_PATH);
    return (n > 0 && n < MAX_PATH) ? std::wstring(buf, n) : fallback;
}

// opencode.exe from MACCHAT_OPENCODE, else from PATH. Empty if not found.
std::wstring OpencodeExe() {
    std::wstring set = Env(L"MACCHAT_OPENCODE", L"");
    if (!set.empty()) return GetFileAttributesW(set.c_str()) != INVALID_FILE_ATTRIBUTES ? set : L"";
    wchar_t path[MAX_PATH];
    DWORD n = SearchPathW(nullptr, L"opencode.exe", nullptr, MAX_PATH, path, nullptr);
    return (n > 0 && n < MAX_PATH) ? std::wstring(path, n) : L"";
}
std::wstring ProjectDir() {
    wchar_t cwd[MAX_PATH];
    DWORD n = GetCurrentDirectoryW(MAX_PATH, cwd);
    return Env(L"MACCHAT_PROJECT_DIR", n ? std::wstring(cwd, n) : L".");
}

std::wstring Widen(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}

// One argument quoted the way CommandLineToArgvW / the C runtime read it back.
std::wstring Quote(const std::wstring& s) {
    std::wstring q = L"\"";
    size_t slashes = 0;
    for (wchar_t c : s) {
        if (c == L'\\') { ++slashes; continue; }
        if (c == L'"') q.append(slashes * 2 + 1, L'\\');
        else q.append(slashes, L'\\');
        slashes = 0;
        q += c;
    }
    q.append(slashes * 2, L'\\');
    return q + L"\"";
}

int HexN(char h) {
    if (h >= '0' && h <= '9') return h - '0';
    if (h >= 'a' && h <= 'f') return h - 'a' + 10;
    if (h >= 'A' && h <= 'F') return h - 'A' + 10;
    return 0;
}

// First "key":"value" in a line, JSON-string unescaped to bytes.
std::string JStr(const std::string& s, const std::string& key) {
    std::string pat = "\"" + key + "\":\"";
    size_t i = s.find(pat);
    if (i == std::string::npos) return "";
    i += pat.size();
    std::string out;
    for (; i < s.size(); ++i) {
        char c = s[i];
        if (c == '"') break;
        if (c != '\\') { out += c; continue; }
        if (++i >= s.size()) break;
        char e = s[i];
        if (e == 'n') out += '\n';
        else if (e == 't') out += '\t';
        else if (e == 'r') out += '\r';
        else if (e == 'b') out += '\b';
        else if (e == 'f') out += '\f';
        else if (e == 'u' && i + 4 < s.size()) {
            unsigned cp = (unsigned)((HexN(s[i+1])<<12)|(HexN(s[i+2])<<8)|(HexN(s[i+3])<<4)|HexN(s[i+4]));
            i += 4;
            if (cp < 0x80) out += (char)cp;
            else if (cp < 0x800) { out += (char)(0xC0|(cp>>6)); out += (char)(0x80|(cp&0x3F)); }
            else { out += (char)(0xE0|(cp>>12)); out += (char)(0x80|((cp>>6)&0x3F)); out += (char)(0x80|(cp&0x3F)); }
        } else out += e; // \" \\ \/ and unknown
    }
    return out;
}

int JInt(const std::string& s, const std::string& key) {
    std::string pat = "\"" + key + "\":";
    size_t i = s.find(pat);
    if (i == std::string::npos) return 0;
    i += pat.size();
    bool neg = false, any = false;
    if (i < s.size() && s[i] == '-') { neg = true; ++i; }
    int v = 0;
    while (i < s.size() && s[i] >= '0' && s[i] <= '9') { v = v * 10 + (s[i] - '0'); ++i; any = true; }
    return any ? (neg ? -v : v) : 0;
}

ToolKind KindOf(const std::string& t) {
    if (t == "bash" || t == "shell" || t == "command") return ToolKind::Command;
    if (t == "read") return ToolKind::Read;
    if (t == "grep" || t == "glob" || t == "search" || t == "find" || t == "list") return ToolKind::Search;
    if (t == "edit" || t == "patch") return ToolKind::Edit;
    if (t == "write") return ToolKind::Write;
    if (t == "webfetch" || t == "websearch" || t == "fetch" || t == "web") return ToolKind::Web;
    return ToolKind::Other;
}

std::wstring DetailFor(const std::string& tool, const std::string& line) {
    std::string d;
    if (tool == "bash" || tool == "shell" || tool == "command") d = JStr(line, "command");
    else if (tool == "read" || tool == "write" || tool == "edit" || tool == "patch") {
        d = JStr(line, "filePath");
        if (d.empty()) d = JStr(line, "path");
    } else if (tool == "grep" || tool == "glob" || tool == "search") d = JStr(line, "pattern");
    else if (tool == "webfetch" || tool == "fetch") d = JStr(line, "url");
    else if (tool == "websearch") d = JStr(line, "query");
    if (d.empty()) d = JStr(line, "title");
    return Widen(d);
}

void TextDelta(const std::string& utf8, const EventSink& emit, const std::atomic<bool>& stop) {
    std::wstring w = Widen(utf8);
    const size_t step = 18;
    for (size_t i = 0; i < w.size(); i += step) {
        if (stop.load()) return;
        Event e;
        e.type = EventType::TextDelta;
        e.text = w.substr(i, step);
        emit(e);
        std::this_thread::sleep_for(std::chrono::milliseconds(6));
    }
}

// Returns true when this line ends the reply (Done or Error).
bool HandleLine(const std::string& line, const std::wstring& chatId,
                const EventSink& emit, const std::atomic<bool>& stop) {
    std::string type = JStr(line, "type");
    if (type == "text") {
        std::string t = JStr(line, "text");
        if (!t.empty()) TextDelta(t, emit, stop);
        return false;
    }
    if (type == "reasoning") {
        std::string t = JStr(line, "text");
        if (!t.empty()) { Event e; e.type = EventType::ThinkingDelta; e.text = Widen(t); emit(e); }
        return false;
    }
    if (type == "tool_use") {
        std::string tool = JStr(line, "tool");
        std::wstring id = Widen(JStr(line, "callID"));
        std::string status = JStr(line, "status");
        Event s; s.type = EventType::ToolStart; s.id = id; s.tool = KindOf(tool);
        s.detail = DetailFor(tool, line);
        std::string title = JStr(line, "title");
        if (!title.empty()) s.title = Widen(title);
        emit(s);
        std::string out = JStr(line, "output");
        if (!out.empty()) { Event o; o.type = EventType::ToolOutput; o.id = id; o.text = Widen(out); emit(o); }
        Event e; e.type = EventType::ToolEnd; e.id = id; e.ok = (status != "error"); emit(e);
        return false;
    }
    if (type == "step_start") {
        std::string sid = JStr(line, "sessionID");
        if (!sid.empty()) { std::lock_guard<std::mutex> lk(g_mu); g_sessions[chatId] = Widen(sid); }
        return false;
    }
    if (type == "step_finish") {
        if (JStr(line, "reason") != "stop") return false;
        Event e; e.type = EventType::Done;
        e.inputTokens = JInt(line, "input");
        e.outputTokens = JInt(line, "output");
        emit(e);
        return true;
    }
    if (type == "error") {
        std::string t = JStr(line, "message");
        if (t.empty()) t = JStr(line, "text");
        Event e; e.type = EventType::Error;
        e.text = Widen(t.empty() ? "opencode error" : t);
        emit(e);
        return true;
    }
    return false;
}

void Fail(const EventSink& emit, const wchar_t* why) {
    Event e; e.type = EventType::Error; e.text = why; emit(e);
}

} // namespace

bool Configured() { return true; }

std::vector<ModelInfo> Models() {
    std::vector<ModelInfo> v;
    auto add = [&](const wchar_t* id, const wchar_t* name) {
        ModelInfo m; m.id = id; m.name = name; m.provider = L"OpenCode Free"; v.push_back(m);
    };
    add(L"opencode/deepseek-v4.1-flash-free", L"DeepSeek Flash");
    add(L"opencode/nemotron-3.5-lightning-free", L"Nemotron Lightning");
    add(L"opencode/big-pickle", L"Big Pickle");
    return v;
}

void Reply(const Request& request, const EventSink& emit, const std::atomic<bool>& stop) {
    std::wstring msg;
    for (auto it = request.history.rbegin(); it != request.history.rend(); ++it)
        if (it->role == Role::User) { msg = it->text; break; }

    std::wstring session;
    { std::lock_guard<std::mutex> lk(g_mu); auto it = g_sessions.find(request.chatId); if (it != g_sessions.end()) session = it->second; }

    std::wstring exe = OpencodeExe();
    if (exe.empty()) {
        Fail(emit, L"opencode.exe was not found. Install opencode, or set MACCHAT_OPENCODE to its full path.");
        return;
    }
    std::wstring cmd = Quote(exe) + L" run --format json";
    if (!session.empty()) cmd += L" --session " + Quote(session);
    if (!request.model.empty()) cmd += L" --model " + Quote(request.model);
    cmd += L" " + Quote(msg);

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    HANDLE rd = nullptr, wr = nullptr;
    if (!CreatePipe(&rd, &wr, &sa, 0)) { Fail(emit, L"could not open a pipe for opencode"); return; }
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);

    HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                             &sa, OPEN_EXISTING, 0, nullptr);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = wr;
    si.hStdError = wr;
    si.hStdInput = nul;

    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> line(cmd.begin(), cmd.end());
    line.push_back(0);
    std::wstring cwd = ProjectDir();
    BOOL ok = CreateProcessW(nullptr, line.data(), nullptr, nullptr, TRUE,
                             CREATE_NO_WINDOW, nullptr, cwd.c_str(), &si, &pi);
    CloseHandle(wr);
    if (nul && nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
    if (!ok) { CloseHandle(rd); Fail(emit, L"opencode could not be started (check MACCHAT_OPENCODE)."); return; }
    { std::lock_guard<std::mutex> lk(g_mu); g_proc = pi.hProcess; }

    std::string buf;
    bool ended = false;
    char tmp[4096];
    DWORD got = 0;
    while (!stop.load()) {
        if (!ReadFile(rd, tmp, sizeof(tmp), &got, nullptr) || got == 0) break;
        buf.append(tmp, got);
        size_t pos;
        while ((pos = buf.find('\n')) != std::string::npos) {
            std::string l = buf.substr(0, pos);
            buf.erase(0, pos + 1);
            if (!l.empty() && l.back() == '\r') l.pop_back();
            if (l.empty()) continue;
            if (HandleLine(l, request.chatId, emit, stop)) { ended = true; break; }
        }
        if (ended) break;
    }
    if (!ended && !buf.empty() && !stop.load()) {
        if (!buf.empty() && buf.back() == '\r') buf.pop_back();
        if (HandleLine(buf, request.chatId, emit, stop)) ended = true;
    }

    // Clear g_proc before the handle is closed, so Stop() never uses a closed handle.
    { std::lock_guard<std::mutex> lk(g_mu); TerminateProcess(pi.hProcess, 0); g_proc = nullptr; }
    WaitForSingleObject(pi.hProcess, 1500);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    CloseHandle(rd);

    if (!ended && !stop.load()) Fail(emit, L"opencode ended without a reply.");
}

void Stop() {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_proc) TerminateProcess(g_proc, 0);
}

} // namespace macchat
