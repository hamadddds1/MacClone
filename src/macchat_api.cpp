// MacChat -> opencode.
//
// Reply() runs:  opencode run --format json [--session <id>] [--model <model>] "<prompt>"
// in the project folder and parses opencode's JSON events on stdout into MacChat Event values
// (thinking, text, tools, done). The session id from the first reply is reused for the rest of
// the chat, so opencode keeps the conversation.
//
// Where opencode is found, first match wins:
//   1. The path picked in MacChat (model menu > Choose opencode), or MACCHAT_OPENCODE.
//   2. opencode.exe / opencode-cli.exe on PATH. PATH is read fresh from the registry every time,
//      so an install made after MacClone started is found without restarting MacClone.
//   3. The usual install folders: ~/.opencode/bin (install script), ~/.bun/bin, Scoop shims,
//      npm (%APPDATA%\npm and the real exe inside its node_modules), WinGet links, Chocolatey,
//      mise, and opencode folders under Program Files and AppData (the desktop app's CLI).
//   4. opencode.cmd / opencode.bat (npm shims), run through cmd.exe.
// Only console programs count, so the desktop app's window program is never started by mistake.
//
// Other settings (environment variables, all optional):
//   MACCHAT_PROJECT_DIR    folder opencode works in (default: your user folder)
//   MACCHAT_OPENCODE_ARGS  extra arguments added before the message (for example --agent build)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "macchat_api.h"
#include <windows.h>
#include <algorithm>
#include <chrono>
#include <cwctype>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace macchat {
namespace {

std::mutex g_mu;
std::map<std::wstring, std::wstring> g_sessions; // chatId -> opencode sessionID
HANDLE g_job = nullptr;                            // the running reply's processes (opencode and its children)
std::wstring g_pickedPath;                         // chosen in MacChat
std::wstring g_lastFound;                          // where opencode was found last time

std::wstring Env(const wchar_t* name, const std::wstring& fallback) {
    DWORD n = GetEnvironmentVariableW(name, nullptr, 0);
    if (n == 0) return fallback;
    std::wstring v(n, L'\0');
    n = GetEnvironmentVariableW(name, &v[0], n);
    v.resize(n);
    return v.empty() ? fallback : v;
}

std::wstring Lower(std::wstring s) {
    for (auto& c : s) c = static_cast<wchar_t>(towlower(c));
    return s;
}

std::wstring Expand(const std::wstring& s) {
    DWORD n = ExpandEnvironmentStringsW(s.c_str(), nullptr, 0);
    if (n == 0) return s;
    std::wstring out(n, L'\0');
    n = ExpandEnvironmentStringsW(s.c_str(), &out[0], n);
    out.resize(n > 0 ? n - 1 : 0);
    return out;
}

std::wstring RegString(HKEY root, const wchar_t* key, const wchar_t* name) {
    DWORD bytes = 0;
    if (RegGetValueW(root, key, name, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND, nullptr, nullptr, &bytes) != ERROR_SUCCESS ||
        bytes < sizeof(wchar_t))
        return L"";
    std::wstring v(bytes / sizeof(wchar_t), L'\0');
    if (RegGetValueW(root, key, name, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND, nullptr, &v[0], &bytes) != ERROR_SUCCESS)
        return L"";
    v.resize(wcsnlen(v.c_str(), v.size()));
    return Expand(v);
}

// PATH as Windows has it now (machine + user, from the registry), then MacClone's own.
std::wstring FreshPath() {
    std::wstring p = RegString(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Environment", L"Path");
    const std::wstring user = RegString(HKEY_CURRENT_USER, L"Environment", L"Path");
    if (!user.empty()) p += (p.empty() ? L"" : L";") + user;
    const std::wstring own = Env(L"PATH", L"");
    if (!own.empty()) p += (p.empty() ? L"" : L";") + own;
    return p;
}

std::vector<std::wstring> SplitPath(const std::wstring& p) {
    std::vector<std::wstring> out, seen;
    size_t i = 0;
    while (i <= p.size()) {
        size_t j = p.find(L';', i);
        if (j == std::wstring::npos) j = p.size();
        std::wstring d = p.substr(i, j - i);
        d.erase(std::remove(d.begin(), d.end(), L'"'), d.end());
        while (!d.empty() && (d.back() == L' ' || d.back() == L'\\')) d.pop_back();
        while (!d.empty() && d.front() == L' ') d.erase(d.begin());
        if (!d.empty() && std::find(seen.begin(), seen.end(), Lower(d)) == seen.end()) {
            seen.push_back(Lower(d));
            out.push_back(d);
        }
        i = j + 1;
    }
    return out;
}

bool IsFile(const std::wstring& p) {
    const DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

bool IsDir(const std::wstring& p) {
    const DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

bool EndsWith(const std::wstring& s, const wchar_t* tail) {
    const size_t n = wcslen(tail);
    return s.size() >= n && Lower(s.substr(s.size() - n)) == tail;
}

// A console program (the opencode CLI), not a window program (the desktop app).
bool IsConsoleExe(const std::wstring& path) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    bool console = false;
    IMAGE_DOS_HEADER dos = {};
    DWORD got = 0;
    if (ReadFile(f, &dos, sizeof(dos), &got, nullptr) && got == sizeof(dos) && dos.e_magic == IMAGE_DOS_SIGNATURE) {
        // Signature (4) + file header (20) + the optional header's Subsystem field (offset 68).
        BYTE buf[4 + 20 + 70] = {};
        LARGE_INTEGER at;
        at.QuadPart = dos.e_lfanew;
        if (SetFilePointerEx(f, at, nullptr, FILE_BEGIN) && ReadFile(f, buf, sizeof(buf), &got, nullptr) && got == sizeof(buf) &&
            memcmp(buf, "PE\0\0", 4) == 0) {
            const WORD subsystem = static_cast<WORD>(buf[24 + 68] | (buf[24 + 69] << 8));
            console = subsystem == IMAGE_SUBSYSTEM_WINDOWS_CUI;
        }
    }
    CloseHandle(f);
    return console;
}

struct Found {
    std::wstring path;
    bool script = false; // .cmd / .bat: run through cmd.exe
};

const wchar_t* const kExeNames[] = {L"opencode.exe", L"opencode-cli.exe"};
const wchar_t* const kScriptNames[] = {L"opencode.cmd", L"opencode.bat"};

bool ExeIn(const std::wstring& dir, Found* f) {
    for (const wchar_t* n : kExeNames) {
        const std::wstring p = dir + L"\\" + n;
        if (IsFile(p) && IsConsoleExe(p)) {
            *f = Found{p, false};
            return true;
        }
    }
    return false;
}

// Looks for the CLI inside folders named like opencode under root (the desktop app's folder,
// npm's node_modules\opencode-ai or @opencode, Scoop and WinGet package folders).
bool DeepFind(const std::wstring& dir, int depth, bool inside, Found* f) {
    if (inside && ExeIn(dir, f)) return true;
    if (depth <= 0) return false;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileExW((dir + L"\\*").c_str(), FindExInfoBasic, &fd, FindExSearchLimitToDirectories, nullptr, 0);
    if (h == INVALID_HANDLE_VALUE) return false;
    bool found = false;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        const std::wstring name = fd.cFileName;
        if (name == L"." || name == L"..") continue;
        const bool match = inside || Lower(name).find(L"opencode") != std::wstring::npos;
        // Outside an opencode folder only one level is listed (AppData has many folders).
        if (!match && !inside) continue;
        if (DeepFind(dir + L"\\" + name, depth - 1, true, f)) found = true;
    } while (!found && FindNextFileW(h, &fd));
    FindClose(h);
    return found;
}

// Finds opencode; looked lists the places searched (for the error message).
Found FindOpencode(std::wstring* looked) {
    Found f;
    std::wstring picked;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        picked = g_pickedPath;
    }
    if (picked.empty()) picked = Env(L"MACCHAT_OPENCODE", L"");
    if (!picked.empty()) {
        picked = Expand(picked);
        if (IsDir(picked) && ExeIn(picked, &f)) return f;
        if (IsFile(picked)) return Found{picked, EndsWith(picked, L".cmd") || EndsWith(picked, L".bat")};
        *looked += L"\n- " + picked + L" (not found)";
    }
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (!g_lastFound.empty() && IsFile(g_lastFound))
            return Found{g_lastFound, EndsWith(g_lastFound, L".cmd") || EndsWith(g_lastFound, L".bat")};
    }
    const std::wstring home = Env(L"USERPROFILE", L""), appdata = Env(L"APPDATA", L""), local = Env(L"LOCALAPPDATA", L"");
    const std::wstring pf = Env(L"ProgramFiles", L""), pd = Env(L"ProgramData", L"C:\\ProgramData");

    std::vector<std::wstring> dirs = SplitPath(FreshPath());
    *looked += L"\n- every folder on PATH";
    const std::wstring known[] = {
        home + L"\\.opencode\\bin", home + L"\\.bun\\bin", home + L"\\scoop\\shims", appdata + L"\\npm",
        local + L"\\Microsoft\\WinGet\\Links", pd + L"\\chocolatey\\bin", local + L"\\mise\\shims",
        home + L"\\.local\\bin"};
    for (const auto& d : known) {
        if (d.size() > 4 && std::find(dirs.begin(), dirs.end(), d) == dirs.end()) dirs.push_back(d);
    }
    *looked += L"\n- ~\\.opencode\\bin, ~\\.bun\\bin, Scoop, npm, WinGet, Chocolatey and mise folders";
    for (const auto& d : dirs)
        if (ExeIn(d, &f)) return f;

    const std::wstring roots[] = {appdata + L"\\npm\\node_modules", local + L"\\Programs", local, pf,
                                  home + L"\\scoop\\apps", local + L"\\Microsoft\\WinGet\\Packages", local + L"\\mise\\installs"};
    *looked += L"\n- opencode folders in Program Files, AppData and npm's node_modules";
    for (const auto& r : roots)
        if (r.size() > 4 && IsDir(r) && DeepFind(r, 5, false, &f)) return f;

    for (const auto& d : dirs)
        for (const wchar_t* n : kScriptNames) {
            const std::wstring p = d + L"\\" + n;
            if (IsFile(p)) return Found{p, true};
        }
    return Found{};
}

std::wstring ProjectDir() {
    std::wstring d = Expand(Env(L"MACCHAT_PROJECT_DIR", L""));
    if (!d.empty() && IsDir(d)) return d;
    d = Env(L"USERPROFILE", L"");
    if (!d.empty() && IsDir(d)) return d;
    wchar_t cwd[MAX_PATH];
    const DWORD n = GetCurrentDirectoryW(MAX_PATH, cwd);
    return n ? std::wstring(cwd, n) : L".";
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

// For a .cmd shim the command line goes through cmd.exe, which ends a command at a line break
// and gives " a meaning of its own: keep the message on one line and without double quotes.
std::wstring ForCmd(const std::wstring& s) {
    std::wstring o;
    for (wchar_t c : s) {
        if (c == L'\r') continue;
        if (c == L'\n') c = L' ';
        if (c == L'"') c = L'\'';
        o += c;
    }
    return o;
}

// The environment for opencode: MacClone's own, with PATH as Windows has it now.
std::vector<wchar_t> FreshEnvironment() {
    std::vector<wchar_t> env;
    if (wchar_t* block = GetEnvironmentStringsW()) {
        for (const wchar_t* p = block; *p; p += wcslen(p) + 1) {
            if (_wcsnicmp(p, L"PATH=", 5) == 0) continue;
            env.insert(env.end(), p, p + wcslen(p) + 1);
        }
        FreeEnvironmentStringsW(block);
    }
    const std::wstring path = L"PATH=" + FreshPath();
    env.insert(env.end(), path.c_str(), path.c_str() + path.size() + 1);
    env.push_back(L'\0');
    return env;
}

// Removes terminal colour codes from opencode's plain output.
std::string StripAnsi(const std::string& s) {
    std::string o;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\x1b') {
            if (i + 1 < s.size() && s[i + 1] == '[') {
                i += 2;
                while (i < s.size() && !(s[i] >= '@' && s[i] <= '~')) ++i;
            }
            continue;
        }
        o += s[i];
    }
    return o;
}

std::wstring Widen(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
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
                const EventSink& emit, const std::atomic<bool>& stop, bool& sawText) {
    std::string type = JStr(line, "type");
    if (type == "text") {
        std::string t = JStr(line, "text");
        if (!t.empty()) {
            sawText = true;
            TextDelta(t, emit, stop);
        }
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
    if (type == "compaction" || line.find("\"type\":\"compaction\"") != std::string::npos) {
        Event e; e.type = EventType::Compacted; emit(e);
        return false;
    }
    if (type == "step_finish") {
        if (JStr(line, "reason") != "stop") return false;
        Event e; e.type = EventType::Done;
        // "tokens":{"input":..,"output":..,"reasoning":..,"cache":{"read":..,"write":..}}
        size_t at = line.find("\"tokens\":");
        const std::string tok = at == std::string::npos ? line : line.substr(at);
        e.inputTokens = JInt(tok, "input");
        e.outputTokens = JInt(tok, "output");
        int cacheRead = 0, cacheWrite = 0;
        at = tok.find("\"cache\":");
        if (at != std::string::npos) {
            const std::string c = tok.substr(at, 120);
            cacheRead = JInt(c, "read");
            cacheWrite = JInt(c, "write");
        }
        e.contextTokens = e.inputTokens + e.outputTokens + JInt(tok, "reasoning") + cacheRead + cacheWrite;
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

void Fail(const EventSink& emit, const std::wstring& why) {
    Event e;
    e.type = EventType::Error;
    e.text = why;
    emit(e);
}

} // namespace

void SetBackendPath(const std::wstring& path) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_pickedPath = path;
    g_lastFound.clear();
}

std::wstring BackendPath() {
    std::wstring looked;
    return FindOpencode(&looked).path;
}

bool Configured() { return true; }

std::wstring BackendSession(const std::wstring& chatId) {
    std::lock_guard<std::mutex> lk(g_mu);
    auto it = g_sessions.find(chatId);
    return it == g_sessions.end() ? L"" : it->second;
}

void SetBackendSession(const std::wstring& chatId, const std::wstring& backendId) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (backendId.empty()) g_sessions.erase(chatId);
    else g_sessions[chatId] = backendId;
}

std::vector<ModelInfo> Models() {
    std::vector<ModelInfo> v;
    auto add = [&](const wchar_t* id, const wchar_t* name) {
        // opencode's free models keep about 128k tokens in mind; the meter is a guide, not exact.
        ModelInfo m; m.id = id; m.name = name; m.provider = L"OpenCode Free"; m.contextWindow = 128000; v.push_back(m);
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
    {
        std::lock_guard<std::mutex> lk(g_mu);
        auto it = g_sessions.find(request.chatId);
        if (it != g_sessions.end()) session = it->second;
    }

    std::wstring looked;
    const Found oc = FindOpencode(&looked);
    if (oc.path.empty()) {
        Fail(emit, L"I couldn't find the opencode command-line program. I looked in:" + looked +
                       L"\n\nPick it with the model menu > Choose opencode…, or install the CLI (for example "
                       L"npm i -g @opencode/cli) and send again.");
        return;
    }
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_lastFound = oc.path;
    }

    std::wstring args = L" run --format json";
    if (!session.empty()) args += L" --session " + Quote(session);
    if (!request.model.empty()) args += L" --model " + Quote(request.model);
    const std::wstring extra = Env(L"MACCHAT_OPENCODE_ARGS", L"");
    if (!extra.empty()) args += L" " + extra;
    std::wstring cmd;
    if (oc.script) {
        // cmd /s /c "<shim> args": /s strips only the outer quotes, so everything inside stays as is.
        wchar_t sys[MAX_PATH];
        const UINT n = GetSystemDirectoryW(sys, MAX_PATH);
        const std::wstring cmdExe = (n ? std::wstring(sys, n) : std::wstring(L"C:\\Windows\\System32")) + L"\\cmd.exe";
        cmd = Quote(cmdExe) + L" /d /s /c \"" + Quote(oc.path) + args + L" " + Quote(ForCmd(msg)) + L"\"";
    } else {
        cmd = Quote(oc.path) + args + L" " + Quote(msg);
    }

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    HANDLE rd = nullptr, wr = nullptr;
    if (!CreatePipe(&rd, &wr, &sa, 0)) { Fail(emit, L"Couldn't open a pipe to opencode."); return; }
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = wr;
    si.hStdError = wr;
    si.hStdInput = nul;

    // A job holds opencode and everything it starts, so Stop ends all of it (a pipe kept open by
    // a leftover child would otherwise keep the reply waiting).
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    if (job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION li = {};
        li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(job, JobObjectExtendedLimitInformation, &li, sizeof(li));
    }

    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> line(cmd.begin(), cmd.end());
    line.push_back(0);
    std::vector<wchar_t> env = FreshEnvironment();
    const std::wstring cwd = ProjectDir();
    const BOOL ok = CreateProcessW(nullptr, line.data(), nullptr, nullptr, TRUE,
                                   CREATE_NO_WINDOW | CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT, env.data(), cwd.c_str(), &si, &pi);
    CloseHandle(wr);
    if (nul && nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
    if (!ok) {
        const DWORD err = GetLastError();
        CloseHandle(rd);
        if (job) CloseHandle(job);
        Fail(emit, L"opencode couldn't be started (" + oc.path + L", error " + std::to_wstring(err) + L").");
        return;
    }
    if (job) AssignProcessToJobObject(job, pi.hProcess);
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_job = job;
    }
    ResumeThread(pi.hThread);

    // When opencode itself exits, a program it started may still hold the pipe open, which would
    // keep ReadFile waiting forever. Give it a moment to flush, then end what is left.
    HANDLE done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::thread watcher([&] {
        const HANDLE both[2] = {pi.hProcess, done};
        if (WaitForMultipleObjects(2, both, FALSE, INFINITE) != WAIT_OBJECT_0) return;
        if (WaitForSingleObject(done, 1500) == WAIT_OBJECT_0) return;
        if (job) TerminateJobObject(job, 0);
    });

    std::string buf, plain; // plain: output that isn't a JSON event (errors, warnings)
    bool ended = false, sawText = false;
    char tmp[4096];
    DWORD got = 0;
    auto take = [&](std::string l) {
        if (!l.empty() && l.back() == '\r') l.pop_back();
        if (l.empty()) return;
        if (l[0] != '{') {
            plain += StripAnsi(l) + "\n";
            if (plain.size() > 4000) plain.erase(0, plain.size() - 4000);
            return;
        }
        if (HandleLine(l, request.chatId, emit, stop, sawText)) ended = true;
    };
    while (!stop.load() && !ended) {
        if (!ReadFile(rd, tmp, sizeof(tmp), &got, nullptr) || got == 0) break;
        buf.append(tmp, got);
        size_t pos;
        while (!ended && (pos = buf.find('\n')) != std::string::npos) {
            std::string l = buf.substr(0, pos);
            buf.erase(0, pos + 1);
            take(l);
        }
    }
    if (!ended && !buf.empty() && !stop.load()) take(buf);

    SetEvent(done);
    watcher.join();
    CloseHandle(done);
    {
        // Clear g_job before it is closed, so Stop() never uses a closed handle.
        std::lock_guard<std::mutex> lk(g_mu);
        g_job = nullptr;
        if (job) TerminateJobObject(job, 0);
        else TerminateProcess(pi.hProcess, 0);
    }
    DWORD code = 0;
    WaitForSingleObject(pi.hProcess, 1500);
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    CloseHandle(rd);
    if (job) CloseHandle(job);

    if (ended || stop.load()) return;
    if (sawText) {
        // opencode finished without its usual last event; the answer is complete anyway.
        Event e;
        e.type = EventType::Done;
        emit(e);
        return;
    }
    std::string out = plain;
    while (!out.empty() && (out.back() == '\n' || out.back() == ' ')) out.pop_back();
    if (out.size() > 900) out = "…" + out.substr(out.size() - 900);
    std::wstring why = L"opencode stopped without an answer";
    if (code != 0 && code != STILL_ACTIVE) why += L" (exit code " + std::to_wstring(static_cast<int>(code)) + L")";
    why += out.empty() ? L"." : L":\n\n" + Widen(out);
    Fail(emit, why);
}

void Stop() {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_job) TerminateJobObject(g_job, 1);
}

} // namespace macchat
