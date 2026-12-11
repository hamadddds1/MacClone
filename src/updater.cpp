#include "updater.h"

#include <bcrypt.h>
#include <shlobj.h>
#include <winhttp.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <vector>

#ifndef WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY
#define WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY 4
#endif

namespace update {

namespace {

const wchar_t kOfficialFeed[] = L"https://api.github.com/repos/hamadddds1/MacClone/releases/latest";
const wchar_t kOfficialDownloads[] = L"https://github.com/hamadddds1/MacClone/releases/download/";
const char kManifestMark[] = "<!-- macclone-update";
const uint64_t kMaxFeed = 2ull << 20;       // 2 MB of JSON is far more than a release ever has
const uint64_t kMaxInstaller = 300ull << 20; // a sane upper bound for the installer

std::wstring g_feedOverride;

// ---- a small JSON reader --------------------------------------------------------------------------

struct JVal {
    enum Type { kNull, kBool, kNum, kStr, kArr, kObj } t = kNull;
    bool b = false;
    double n = 0;
    std::string s;
    std::vector<JVal> a;
    std::vector<std::pair<std::string, JVal>> o;
    const JVal* Get(const char* key) const {
        if (t != kObj) return nullptr;
        for (const auto& kv : o)
            if (kv.first == key) return &kv.second;
        return nullptr;
    }
    std::string Str(const char* key) const {
        const JVal* v = Get(key);
        return v && v->t == JVal::kStr ? v->s : std::string();
    }
    double Num(const char* key) const {
        const JVal* v = Get(key);
        return v && v->t == JVal::kNum ? v->n : 0.0;
    }
    bool Bool(const char* key) const {
        const JVal* v = Get(key);
        return v && v->t == JVal::kBool && v->b;
    }
};

class JParser {
public:
    JParser(const char* p, const char* e) : p_(p), e_(e) {}
    bool ParseAll(JVal& v) {
        if (!Value(v, 0)) return false;
        Ws();
        return p_ == e_;
    }

private:
    void Ws() {
        while (p_ < e_ && (*p_ == ' ' || *p_ == '\t' || *p_ == '\r' || *p_ == '\n')) ++p_;
    }
    bool Lit(const char* w) {
        const size_t n = strlen(w);
        if (static_cast<size_t>(e_ - p_) < n || memcmp(p_, w, n) != 0) return false;
        p_ += n;
        return true;
    }
    static void PutUtf8(std::string& out, unsigned cp) {
        if (cp < 0x80) out += static_cast<char>(cp);
        else if (cp < 0x800) {
            out += static_cast<char>(0xC0 | (cp >> 6));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            out += static_cast<char>(0xE0 | (cp >> 12));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | (cp >> 18));
            out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        }
    }
    bool Hex4(unsigned& v) {
        if (e_ - p_ < 4) return false;
        v = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = *p_++;
            v <<= 4;
            if (c >= '0' && c <= '9') v |= c - '0';
            else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10;
            else return false;
        }
        return true;
    }
    bool String(std::string& out) {
        if (p_ >= e_ || *p_ != '"') return false;
        ++p_;
        while (p_ < e_) {
            const char c = *p_++;
            if (c == '"') return true;
            if (static_cast<unsigned char>(c) < 0x20) return false;
            if (c != '\\') {
                out += c;
                continue;
            }
            if (p_ >= e_) return false;
            const char x = *p_++;
            switch (x) {
            case '"': out += '"'; break;
            case '\\': out += '\\'; break;
            case '/': out += '/'; break;
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'n': out += '\n'; break;
            case 'r': out += '\r'; break;
            case 't': out += '\t'; break;
            case 'u': {
                unsigned cp = 0;
                if (!Hex4(cp)) return false;
                if (cp >= 0xD800 && cp < 0xDC00 && e_ - p_ >= 6 && p_[0] == '\\' && p_[1] == 'u') {
                    p_ += 2;
                    unsigned lo = 0;
                    if (!Hex4(lo)) return false;
                    if (lo >= 0xDC00 && lo < 0xE000) cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    else cp = 0xFFFD;
                } else if (cp >= 0xD800 && cp < 0xE000) {
                    cp = 0xFFFD;
                }
                PutUtf8(out, cp);
                break;
            }
            default: return false;
            }
        }
        return false;
    }
    bool Value(JVal& v, int depth) {
        if (depth > 64) return false;
        Ws();
        if (p_ >= e_) return false;
        const char c = *p_;
        if (c == '{') {
            ++p_;
            v.t = JVal::kObj;
            Ws();
            if (p_ < e_ && *p_ == '}') {
                ++p_;
                return true;
            }
            for (;;) {
                Ws();
                std::string key;
                if (!String(key)) return false;
                Ws();
                if (p_ >= e_ || *p_ != ':') return false;
                ++p_;
                JVal child;
                if (!Value(child, depth + 1)) return false;
                v.o.emplace_back(std::move(key), std::move(child));
                Ws();
                if (p_ < e_ && *p_ == ',') {
                    ++p_;
                    continue;
                }
                if (p_ < e_ && *p_ == '}') {
                    ++p_;
                    return true;
                }
                return false;
            }
        }
        if (c == '[') {
            ++p_;
            v.t = JVal::kArr;
            Ws();
            if (p_ < e_ && *p_ == ']') {
                ++p_;
                return true;
            }
            for (;;) {
                JVal child;
                if (!Value(child, depth + 1)) return false;
                v.a.push_back(std::move(child));
                Ws();
                if (p_ < e_ && *p_ == ',') {
                    ++p_;
                    continue;
                }
                if (p_ < e_ && *p_ == ']') {
                    ++p_;
                    return true;
                }
                return false;
            }
        }
        if (c == '"') {
            v.t = JVal::kStr;
            return String(v.s);
        }
        if (Lit("true")) {
            v.t = JVal::kBool;
            v.b = true;
            return true;
        }
        if (Lit("false")) {
            v.t = JVal::kBool;
            return true;
        }
        if (Lit("null")) return true;
        const char* start = p_;
        while (p_ < e_ && (strchr("+-.eE", *p_) || (*p_ >= '0' && *p_ <= '9'))) ++p_;
        if (p_ == start) return false;
        const std::string num(start, p_);
        char* end = nullptr;
        v.t = JVal::kNum;
        v.n = strtod(num.c_str(), &end);
        return end && *end == 0;
    }
    const char* p_;
    const char* e_;
};

bool ParseJson(const std::string& s, JVal& out) {
    size_t start = 0;
    if (s.size() >= 3 && static_cast<unsigned char>(s[0]) == 0xEF && static_cast<unsigned char>(s[1]) == 0xBB &&
        static_cast<unsigned char>(s[2]) == 0xBF)
        start = 3; // a UTF-8 mark from a file saved in Notepad
    JParser p(s.data() + start, s.data() + s.size());
    return p.ParseAll(out);
}

std::wstring W(const std::string& s) { return mc::Utf8ToWide(s); }

bool StartsWithI(const std::wstring& s, const std::wstring& prefix) {
    return s.size() >= prefix.size() && mc::ToLower(s.substr(0, prefix.size())) == mc::ToLower(prefix);
}

bool IsHex64(const std::wstring& s) {
    if (s.size() != 64) return false;
    for (wchar_t c : s)
        if (!((c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f'))) return false;
    return true;
}

bool IsVersion(const std::wstring& s) {
    if (s.empty() || s.size() > 32) return false;
    bool digit = false;
    for (wchar_t c : s) {
        if (c >= L'0' && c <= L'9') digit = true;
        else if (c != L'.') return false;
    }
    return digit && s.front() != L'.' && s.back() != L'.';
}

std::wstring StripV(std::wstring v) {
    while (!v.empty() && (v.front() == L'v' || v.front() == L'V' || v.front() == L' ')) v.erase(v.begin());
    while (!v.empty() && v.back() == L' ') v.pop_back();
    return v;
}

bool IsLocalPath(const std::wstring& s) {
    return (s.size() > 2 && s[1] == L':' && (s[2] == L'\\' || s[2] == L'/')) || (s.size() > 2 && s[0] == L'\\' && s[1] == L'\\');
}

// ---- getting bytes: HTTPS (WinHTTP, Windows' own proxy settings) or a local file for tests ---------

std::mutex g_reqMu;
HINTERNET g_req = nullptr; // the request in flight, so Cancel can abort a blocking read

void AbortRequest() {
    std::lock_guard<std::mutex> l(g_reqMu);
    if (g_req) {
        WinHttpCloseHandle(g_req);
        g_req = nullptr;
    }
}

// sink gets each chunk; returning false stops (cancelled). total: the length if known.
bool GetBytes(const std::wstring& url, uint64_t maxBytes, const wchar_t* accept,
              const std::function<bool(const char*, DWORD, uint64_t total)>& sink, std::wstring& error,
              const std::atomic<bool>& cancel) {
    if (IsLocalPath(url)) {
        HANDLE f = CreateFileW(url.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        if (f == INVALID_HANDLE_VALUE) {
            error = L"Couldn't open " + url;
            return false;
        }
        LARGE_INTEGER sz = {};
        GetFileSizeEx(f, &sz);
        const uint64_t total = static_cast<uint64_t>(sz.QuadPart);
        if (total > maxBytes) {
            CloseHandle(f);
            error = L"The file is far larger than expected.";
            return false;
        }
        std::vector<char> buf(64 * 1024);
        DWORD got = 0;
        bool ok = true;
        while (ReadFile(f, buf.data(), static_cast<DWORD>(buf.size()), &got, nullptr) && got > 0) {
            if (cancel || !sink(buf.data(), got, total)) {
                ok = false;
                break;
            }
            // A local copy is instant; pace it a little so tests see the progress move.
            if (GetEnvironmentVariableW(L"MACCLONE_UPDATE_SLOW", nullptr, 0)) Sleep(40);
        }
        CloseHandle(f);
        if (!ok && error.empty()) error = L"Cancelled.";
        return ok;
    }
    if (!StartsWithI(url, L"https://")) {
        error = L"Only secure (https) addresses are used for updates.";
        return false;
    }
    URL_COMPONENTS uc = {sizeof(uc)};
    wchar_t host[256] = {}, path[2048] = {};
    uc.lpszHostName = host;
    uc.dwHostNameLength = static_cast<DWORD>(std::size(host));
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = static_cast<DWORD>(std::size(path));
    wchar_t extra[2048] = {};
    uc.lpszExtraInfo = extra;
    uc.dwExtraInfoLength = static_cast<DWORD>(std::size(extra));
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc)) {
        error = L"The update address isn't valid.";
        return false;
    }
    const std::wstring ua = L"MacClone/" MACCLONE_VERSION L" (Windows; updater)";
    HINTERNET s = WinHttpOpen(ua.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) s = WinHttpOpen(ua.c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) {
        error = L"Windows' internet library couldn't start.";
        return false;
    }
    WinHttpSetTimeouts(s, 15000, 15000, 20000, 30000);
    DWORD redirect = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    WinHttpSetOption(s, WINHTTP_OPTION_REDIRECT_POLICY, &redirect, sizeof(redirect));
    HINTERNET c = WinHttpConnect(s, host, uc.nPort, 0);
    const std::wstring object = std::wstring(path) + extra;
    HINTERNET r = c ? WinHttpOpenRequest(c, L"GET", object.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                         WINHTTP_FLAG_SECURE)
                    : nullptr;
    auto closeAll = [&] {
        {
            std::lock_guard<std::mutex> l(g_reqMu);
            if (g_req == r && r) {
                WinHttpCloseHandle(r);
                g_req = nullptr;
            }
        }
        if (c) WinHttpCloseHandle(c);
        WinHttpCloseHandle(s);
    };
    if (!r) {
        error = L"Couldn't reach " + std::wstring(host) + L".";
        if (c) WinHttpCloseHandle(c);
        WinHttpCloseHandle(s);
        return false;
    }
    {
        std::lock_guard<std::mutex> l(g_reqMu);
        g_req = r;
    }
    if (cancel) {
        closeAll();
        error = L"Cancelled.";
        return false;
    }
    std::wstring headers;
    if (accept) headers = std::wstring(L"Accept: ") + accept + L"\r\n";
    const bool sent = WinHttpSendRequest(r, headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(),
                                         headers.empty() ? 0 : static_cast<DWORD>(-1L), WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
                      WinHttpReceiveResponse(r, nullptr);
    if (!sent) {
        const DWORD e = GetLastError();
        closeAll();
        if (cancel) error = L"Cancelled.";
        else if (e == ERROR_WINHTTP_NAME_NOT_RESOLVED || e == ERROR_WINHTTP_CANNOT_CONNECT || e == ERROR_WINHTTP_TIMEOUT)
            error = L"Couldn't reach " + std::wstring(host) + L". Check your internet connection.";
        else if (e == ERROR_WINHTTP_SECURE_FAILURE)
            error = L"The secure connection to " + std::wstring(host) + L" couldn't be checked, so nothing was downloaded.";
        else error = L"Couldn't reach " + std::wstring(host) + L" (error " + std::to_wstring(e) + L").";
        return false;
    }
    DWORD status = 0, len = sizeof(status);
    WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &len,
                        WINHTTP_NO_HEADER_INDEX);
    if (status != 200) {
        wchar_t remaining[32] = {};
        DWORD rl = sizeof(remaining);
        const bool limited = WinHttpQueryHeaders(r, WINHTTP_QUERY_CUSTOM, L"X-RateLimit-Remaining", remaining, &rl,
                                                 WINHTTP_NO_HEADER_INDEX) &&
                             wcscmp(remaining, L"0") == 0;
        closeAll();
        if ((status == 403 || status == 429) && limited)
            error = L"GitHub limits how often it can be asked. Try again in an hour.";
        else if (status == 404) error = L"No release was found on GitHub.";
        else error = std::wstring(host) + L" answered with error " + std::to_wstring(status) + L".";
        return false;
    }
    uint64_t total = 0;
    wchar_t lenText[32] = {};
    DWORD lt = sizeof(lenText);
    if (WinHttpQueryHeaders(r, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, lenText, &lt, WINHTTP_NO_HEADER_INDEX))
        total = _wcstoui64(lenText, nullptr, 10);
    if (total > maxBytes) {
        closeAll();
        error = L"The download is far larger than expected, so it was stopped.";
        return false;
    }
    std::vector<char> buf(64 * 1024);
    uint64_t got = 0;
    bool ok = true;
    for (;;) {
        DWORD n = 0;
        if (!WinHttpReadData(r, buf.data(), static_cast<DWORD>(buf.size()), &n)) {
            ok = false;
            if (!cancel) error = L"The connection to " + std::wstring(host) + L" broke off. Try again.";
            break;
        }
        if (n == 0) break;
        got += n;
        if (got > maxBytes) {
            ok = false;
            error = L"The download is far larger than expected, so it was stopped.";
            break;
        }
        if (cancel || !sink(buf.data(), n, total)) {
            ok = false;
            break;
        }
    }
    closeAll();
    if (ok && total && got != total) {
        ok = false;
        error = L"The download ended early. Try again.";
    }
    if (!ok && cancel) error = L"Cancelled.";
    return ok;
}

std::wstring Unquote(const std::wstring& s) {
    if (s.size() >= 2 && s.front() == L'"' && s.back() == L'"') return s.substr(1, s.size() - 2);
    return s;
}

} // namespace

// ---- versions, feed, notes ------------------------------------------------------------------------

std::wstring Current() { return MACCLONE_VERSION; }

int Compare(const std::wstring& a0, const std::wstring& b0) {
    const std::wstring a = StripV(a0), b = StripV(b0);
    size_t i = 0, j = 0;
    while (i < a.size() || j < b.size()) {
        unsigned long long x = 0, y = 0;
        while (i < a.size() && a[i] != L'.') x = x * 10 + (iswdigit(a[i]) ? a[i] - L'0' : 0), ++i;
        while (j < b.size() && b[j] != L'.') y = y * 10 + (iswdigit(b[j]) ? b[j] - L'0' : 0), ++j;
        if (x != y) return x < y ? -1 : 1;
        if (i < a.size()) ++i;
        if (j < b.size()) ++j;
    }
    return 0;
}

void SetFeedOverride(const std::wstring& feed) { g_feedOverride = feed; }

std::wstring FeedUrl() {
    wchar_t env[2048] = {};
    if (GetEnvironmentVariableW(L"MACCLONE_UPDATE_FEED", env, static_cast<DWORD>(std::size(env))) && env[0]) return Unquote(env);
    if (!g_feedOverride.empty()) return Unquote(g_feedOverride);
    return kOfficialFeed;
}

bool CustomFeed() { return FeedUrl() != kOfficialFeed; }

std::wstring CleanNotes(const std::wstring& md0) {
    std::wstring md = md0;
    // Hidden comments (the manifest) never show.
    for (size_t p; (p = md.find(L"<!--")) != std::wstring::npos;) {
        const size_t e = md.find(L"-->", p);
        md.erase(p, e == std::wstring::npos ? std::wstring::npos : e + 3 - p);
    }
    std::vector<std::wstring> lines;
    size_t start = 0;
    while (start <= md.size()) {
        size_t e = md.find(L'\n', start);
        if (e == std::wstring::npos) e = md.size();
        std::wstring line = md.substr(start, e - start);
        while (!line.empty() && (line.back() == L'\r' || line.back() == L' ' || line.back() == L'\t')) line.pop_back();
        start = e + 1;
        const bool indented = !line.empty() && (line[0] == L' ' || line[0] == L'\t');
        size_t lead = line.find_first_not_of(L" \t");
        std::wstring t = lead == std::wstring::npos ? L"" : line.substr(lead);
        if (t.rfind(L"**Full Changelog**", 0) == 0 || t.rfind(L"Full Changelog", 0) == 0) continue;
        if (!t.empty() && t[0] == L'#') {
            const size_t h = t.find_first_not_of(L"# ");
            t = h == std::wstring::npos ? L"" : t.substr(h);
            if (mc::ContainsI(t, L"what's new") || mc::ContainsI(t, L"what’s new")) continue; // the card has its own heading
        } else if (t.rfind(L"- ", 0) == 0 || t.rfind(L"* ", 0) == 0) {
            t = L"• " + t.substr(2);
        } else if (indented && !lines.empty() && !lines.back().empty() && !t.empty()) {
            lines.back() += L" " + t; // a bullet that goes on over several lines
            continue;
        }
        lines.push_back(t);
    }
    std::wstring out;
    bool blank = true;
    for (auto& l : lines) {
        // A bullet that opens with a whole sentence in bold ("- **Fixed X.** Details…") keeps just that
        // sentence: the card is small, and the release page has the details.
        if (l.rfind(L"• **", 0) == 0) {
            const size_t close = l.find(L"**", 4);
            if (close != std::wstring::npos && close > 4 && (l[close - 1] == L'.' || l[close - 1] == L'!')) l.erase(close + 2);
        }
        // Light Markdown: **bold**, `code`, [text](link) become plain text.
        std::wstring s;
        for (size_t i = 0; i < l.size(); ++i) {
            if (l.compare(i, 2, L"**") == 0 || l.compare(i, 2, L"__") == 0) {
                ++i;
                continue;
            }
            if (l[i] == L'`') continue;
            if (l[i] == L'[') {
                const size_t close = l.find(L"](", i);
                const size_t end = close == std::wstring::npos ? close : l.find(L')', close);
                if (close != std::wstring::npos && end != std::wstring::npos) {
                    s += l.substr(i + 1, close - i - 1);
                    i = end;
                    continue;
                }
            }
            s += l[i];
        }
        if (s.empty()) {
            if (!blank) out += L"\n";
            blank = true;
            continue;
        }
        if (!out.empty() && !blank) out += L"\n";
        out += s;
        blank = false;
    }
    while (!out.empty() && (out.back() == L'\n' || out.back() == L' ')) out.pop_back();
    while (!out.empty() && out.front() == L'\n') out.erase(out.begin());
    return out;
}

bool ParseFeed(const std::string& json, bool official, Release& out, std::wstring& error) {
    JVal root;
    if (!ParseJson(json, root) || root.t != JVal::kObj) {
        error = L"The update information couldn't be read.";
        return false;
    }
    Release r;
    std::wstring sha, digest, file = L"MacCloneSetup.exe";
    if (root.Get("tag_name")) {
        // GitHub's release, with the manifest CI embeds in the notes.
        if (root.Bool("draft") || root.Bool("prerelease")) {
            error = L"No finished release was found.";
            return false;
        }
        r.version = StripV(W(root.Str("tag_name")));
        r.page = W(root.Str("html_url"));
        const std::string body = root.Str("body");
        const size_t mark = body.find(kManifestMark);
        std::wstring mfVersion;
        uint64_t mfSize = 0;
        if (mark != std::string::npos) {
            const size_t from = mark + strlen(kManifestMark);
            const size_t end = body.find("-->", from);
            JVal mf;
            if (end == std::string::npos || !ParseJson(body.substr(from, end - from), mf) || mf.t != JVal::kObj) {
                error = L"The update manifest in the release is damaged.";
                return false;
            }
            mfVersion = StripV(W(mf.Str("version")));
            if (!mf.Str("file").empty()) file = W(mf.Str("file"));
            sha = mc::ToLower(W(mf.Str("sha256")));
            mfSize = static_cast<uint64_t>(mf.Num("size"));
        }
        if (!mfVersion.empty()) {
            if (Compare(mfVersion, r.version) != 0) {
                error = L"The release's version and its manifest don't agree, so it was left alone.";
                return false;
            }
            r.version = mfVersion;
        }
        const JVal* assets = root.Get("assets");
        bool found = false;
        if (assets && assets->t == JVal::kArr) {
            for (const auto& a : assets->a) {
                if (_wcsicmp(W(a.Str("name")).c_str(), file.c_str()) != 0) continue;
                found = true;
                r.url = W(a.Str("browser_download_url"));
                r.size = static_cast<uint64_t>(a.Num("size"));
                const std::wstring d = mc::ToLower(W(a.Str("digest")));
                if (d.rfind(L"sha256:", 0) == 0) digest = d.substr(7);
                break;
            }
        }
        if (!found) {
            error = L"The newest release has no " + file + L".";
            return false;
        }
        if (mfSize && r.size && mfSize != r.size) {
            error = L"The installer's size doesn't match the release's manifest, so it was left alone.";
            return false;
        }
        if (!r.size) r.size = mfSize;
        if (!sha.empty() && !digest.empty() && sha != digest) {
            error = L"The installer's checksum doesn't match the release's manifest, so it was left alone.";
            return false;
        }
        if (sha.empty()) sha = digest; // releases made before the manifest: GitHub's own checksum
        std::wstring body16 = W(body);
        r.notes = CleanNotes(body16);
    } else {
        // A plain manifest.
        r.version = StripV(W(root.Str("version")));
        r.url = W(root.Str("url"));
        r.size = static_cast<uint64_t>(root.Num("size"));
        sha = mc::ToLower(W(root.Str("sha256")));
        r.notes = CleanNotes(W(root.Str("notes")));
        r.page = W(root.Str("page"));
    }
    if (!IsVersion(r.version)) {
        error = L"The update information has no valid version.";
        return false;
    }
    if (!IsHex64(sha)) {
        error = L"The update has no checksum, so MacClone won't install it.";
        return false;
    }
    r.sha256 = sha;
    if (official) {
        if (!StartsWithI(r.url, kOfficialDownloads)) {
            error = L"The installer isn't on MacClone's own GitHub releases, so it was left alone.";
            return false;
        }
    } else if (!StartsWithI(r.url, L"https://") && !IsLocalPath(r.url)) {
        error = L"The installer's address isn't secure (https), so it was left alone.";
        return false;
    }
    if (r.size > kMaxInstaller) {
        error = L"The installer is far larger than expected, so it was left alone.";
        return false;
    }
    if (!r.page.empty() && !StartsWithI(r.page, L"https://")) r.page.clear();
    out = r;
    return true;
}

std::wstring Sha256OfFile(const std::wstring& path) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (f == INVALID_HANDLE_VALUE) return L"";
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE h = nullptr;
    std::wstring out;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0 &&
        BCryptCreateHash(alg, &h, nullptr, 0, nullptr, 0, 0) >= 0) {
        std::vector<UCHAR> buf(256 * 1024);
        DWORD got = 0;
        bool ok = true;
        while (ReadFile(f, buf.data(), static_cast<DWORD>(buf.size()), &got, nullptr) && got > 0)
            if (BCryptHashData(h, buf.data(), got, 0) < 0) {
                ok = false;
                break;
            }
        UCHAR digest[32];
        if (ok && BCryptFinishHash(h, digest, sizeof(digest), 0) >= 0) {
            static const wchar_t hex[] = L"0123456789abcdef";
            for (UCHAR b : digest) {
                out += hex[b >> 4];
                out += hex[b & 15];
            }
        }
    }
    if (h) BCryptDestroyHash(h);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    CloseHandle(f);
    return out;
}

std::wstring UpdatesDir() {
    std::wstring base;
    PWSTR p = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_CREATE, nullptr, &p)) && p) {
        base = p;
        CoTaskMemFree(p);
    } else {
        wchar_t buf[MAX_PATH] = {};
        GetEnvironmentVariableW(L"LOCALAPPDATA", buf, MAX_PATH);
        base = buf;
    }
    base += L"\\MacClone";
    CreateDirectoryW(base.c_str(), nullptr);
    base += L"\\Updates";
    CreateDirectoryW(base.c_str(), nullptr);
    return base;
}

// ---- the updater ------------------------------------------------------------------------------------

Updater& Updater::Get() {
    static Updater u;
    return u;
}

Status Updater::State() const {
    std::lock_guard<std::mutex> l(mu_);
    posted_ = false;
    return st_;
}

void Updater::Set(Phase p, const std::wstring& error) {
    {
        std::lock_guard<std::mutex> l(mu_);
        st_.phase = p;
        st_.error = error;
        st_.changedAt = mc::Now();
    }
    posted_ = true;
    if (hwnd_) PostMessageW(hwnd_, WM_MC_UPDATE, 0, 0);
}

void Updater::Join() {
    if (worker_.joinable()) worker_.join();
}

void Updater::Check(bool manual) {
    {
        std::lock_guard<std::mutex> l(mu_);
        if (st_.phase == Phase::Checking || st_.phase == Phase::Downloading || st_.phase == Phase::Verifying ||
            st_.phase == Phase::Installing) {
            if (manual) st_.manual = true; // the check under way now answers the user too
            return;
        }
        if (st_.phase == Phase::Ready && !manual) return;
        st_.manual = manual;
        st_.checkFailed = false;
    }
    Join();
    cancel_ = false;
    Set(Phase::Checking);
    worker_ = std::thread([this] {
        std::string body;
        std::wstring error;
        const std::wstring feed = FeedUrl();
        const bool ok = GetBytes(
            feed, kMaxFeed, L"application/vnd.github+json",
            [&](const char* d, DWORD n, uint64_t) {
                body.append(d, n);
                return true;
            },
            error, cancel_);
        Release r;
        if (ok && ParseFeed(body, !CustomFeed(), r, error)) {
            {
                std::lock_guard<std::mutex> l(mu_);
                st_.rel = r;
                st_.done = st_.total = 0;
            }
            mc::Log(L"Update check: newest %ls, running %ls", r.version.c_str(), MACCLONE_VERSION);
            Set(Compare(r.version, Current()) > 0 ? Phase::Available : Phase::UpToDate);
            return;
        }
        if (cancel_) {
            Set(Phase::Idle);
            return;
        }
        mc::Log(L"Update check failed: %ls", error.c_str());
        {
            std::lock_guard<std::mutex> l(mu_);
            st_.checkFailed = true;
        }
        Set(Phase::Failed, error);
    });
}

bool Updater::Fetch(const Release& r, std::wstring& file, std::wstring& error) {
    const std::wstring dir = UpdatesDir();
    file = dir + L"\\MacCloneSetup-" + r.version + L".exe";
    const std::wstring part = file + L".part";
    HANDLE f = CreateFileW(part.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) {
        error = L"Couldn't save the download in " + dir + L".";
        return false;
    }
    const double t0 = mc::Now();
    double lastPost = 0;
    uint64_t done = 0;
    bool writeFailed = false;
    const bool ok = GetBytes(
        r.url, kMaxInstaller, nullptr,
        [&](const char* d, DWORD n, uint64_t total) {
            DWORD w = 0;
            if (!WriteFile(f, d, n, &w, nullptr) || w != n) {
                writeFailed = true;
                return false;
            }
            done += n;
            const double now = mc::Now();
            {
                std::lock_guard<std::mutex> l(mu_);
                st_.done = done;
                st_.total = total ? total : r.size;
                st_.bytesPerSec = now > t0 + 0.2 ? done / (now - t0) : 0;
            }
            // About 30 updates a second at most; the card eases between them.
            if (now - lastPost > 0.033 && !posted_.exchange(true) && hwnd_) {
                lastPost = now;
                PostMessageW(hwnd_, WM_MC_UPDATE, 0, 0);
            }
            return true;
        },
        error, cancel_);
    CloseHandle(f);
    if (!ok || writeFailed) {
        DeleteFileW(part.c_str());
        if (writeFailed) error = L"Couldn't write the download to disk. Is the disk full?";
        return false;
    }
    Set(Phase::Verifying);
    LARGE_INTEGER sz = {};
    WIN32_FILE_ATTRIBUTE_DATA fa = {};
    if (GetFileAttributesExW(part.c_str(), GetFileExInfoStandard, &fa)) {
        sz.LowPart = fa.nFileSizeLow;
        sz.HighPart = static_cast<LONG>(fa.nFileSizeHigh);
    }
    if (r.size && static_cast<uint64_t>(sz.QuadPart) != r.size) {
        DeleteFileW(part.c_str());
        error = L"The download has the wrong size, so it was thrown away. Try again.";
        return false;
    }
    const std::wstring got = Sha256OfFile(part);
    if (got != r.sha256) {
        DeleteFileW(part.c_str());
        mc::Log(L"Update download checksum mismatch: expected %ls, got %ls", r.sha256.c_str(), got.c_str());
        error = L"The download didn't match its checksum, so it was thrown away. Try again.";
        return false;
    }
    if (!MoveFileExW(part.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(part.c_str());
        error = L"Couldn't keep the download in " + dir + L".";
        return false;
    }
    return true;
}

bool Updater::DownloadNow(const Release& r, std::wstring& file, std::wstring& error) {
    cancel_ = false;
    return Fetch(r, file, error);
}

void Updater::Download() {
    Release r;
    {
        std::lock_guard<std::mutex> l(mu_);
        if (st_.phase != Phase::Available && !(st_.phase == Phase::Failed && !st_.checkFailed)) return;
        r = st_.rel;
        st_.done = 0;
        st_.total = r.size;
        st_.bytesPerSec = 0;
        st_.manual = true;
    }
    Join();
    cancel_ = false;
    Set(Phase::Downloading);
    worker_ = std::thread([this, r] {
        std::wstring file, error;
        if (Fetch(r, file, error)) {
            {
                std::lock_guard<std::mutex> l(mu_);
                st_.file = file;
            }
            mc::Log(L"Update %ls downloaded and verified", r.version.c_str());
            Set(Phase::Ready);
            return;
        }
        if (cancel_) {
            Set(Phase::Available);
            return;
        }
        mc::Log(L"Update download failed: %ls", error.c_str());
        Set(Phase::Failed, error);
    });
}

void Updater::Cancel() {
    cancel_ = true;
    AbortRequest();
}

void Updater::Stop() {
    Cancel();
    Join();
}

bool Updater::Install() {
    std::wstring file, version;
    {
        std::lock_guard<std::mutex> l(mu_);
        if (st_.phase != Phase::Ready) return false;
        file = st_.file;
        version = st_.rel.version;
    }
    // Check the file once more right before running it: nothing may have changed it since.
    std::wstring expected;
    {
        std::lock_guard<std::mutex> l(mu_);
        expected = st_.rel.sha256;
    }
    if (Sha256OfFile(file) != expected) {
        Set(Phase::Failed, L"The downloaded installer changed after it was checked, so it wasn't run.");
        return false;
    }
    const std::wstring dir = UpdatesDir();
    const std::wstring report = dir + L"\\result.txt";
    DeleteFileW(report.c_str());
    // What's new, for the card the new MacClone shows after the restart.
    {
        std::wstring notes;
        {
            std::lock_guard<std::mutex> l(mu_);
            notes = st_.rel.notes;
        }
        const std::string u = mc::WideToUtf8(notes);
        HANDLE nf = CreateFileW((dir + L"\\notes.txt").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (nf != INVALID_HANDLE_VALUE) {
            DWORD w = 0;
            WriteFile(nf, u.data(), static_cast<DWORD>(u.size()), &w, nullptr);
            CloseHandle(nf);
        }
    }
    std::wstring line = L"\"" + file + L"\" --update --quiet --launch --report \"" + report + L"\"";
    STARTUPINFOW si = {sizeof(si)};
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(file.c_str(), &line[0], nullptr, nullptr, FALSE, 0, nullptr, dir.c_str(), &si, &pi)) {
        const DWORD e = GetLastError();
        Set(Phase::Failed, L"The installer couldn't start (error " + std::to_wstring(e) + L").");
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    mc::Log(L"Update %ls: installer started", version.c_str());
    Set(Phase::Installing);
    return true;
}

void Updater::Dismiss() {
    std::lock_guard<std::mutex> l(mu_);
    if (st_.phase == Phase::Available || st_.phase == Phase::UpToDate || st_.phase == Phase::Failed) {
        st_.phase = Phase::Idle;
        st_.manual = false;
    }
}

Outcome TakeOutcome() {
    Outcome o;
    const std::wstring path = UpdatesDir() + L"\\result.txt";
    WIN32_FILE_ATTRIBUTE_DATA fa = {};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fa)) return o;
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    ULARGE_INTEGER a, b;
    a.LowPart = fa.ftLastWriteTime.dwLowDateTime;
    a.HighPart = fa.ftLastWriteTime.dwHighDateTime;
    b.LowPart = now.dwLowDateTime;
    b.HighPart = now.dwHighDateTime;
    const bool fresh = b.QuadPart >= a.QuadPart && b.QuadPart - a.QuadPart < 15ull * 60 * 10000000;
    std::string text;
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f != INVALID_HANDLE_VALUE) {
        char buf[8192];
        DWORD got = 0;
        if (ReadFile(f, buf, sizeof(buf), &got, nullptr)) text.assign(buf, got);
        CloseHandle(f);
    }
    DeleteFileW(path.c_str());
    if (!fresh || text.find("MacClone install") == std::string::npos) return o;
    const std::wstring t = mc::Utf8ToWide(text);
    auto field = [&](const wchar_t* key) {
        const size_t p = t.find(key);
        if (p == std::wstring::npos) return std::wstring();
        const size_t s = p + wcslen(key);
        const size_t e = t.find_first_of(L"\r\n", s);
        return t.substr(s, e == std::wstring::npos ? std::wstring::npos : e - s);
    };
    o.found = true;
    o.ok = field(L"result: ") == L"ok";
    const std::wstring notesPath = UpdatesDir() + L"\\notes.txt";
    HANDLE nf = CreateFileW(notesPath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (nf != INVALID_HANDLE_VALUE) {
        std::string n(64 * 1024, '\0');
        DWORD got = 0;
        if (ReadFile(nf, &n[0], static_cast<DWORD>(n.size()), &got, nullptr)) o.notes = mc::Utf8ToWide(n.substr(0, got));
        CloseHandle(nf);
    }
    DeleteFileW(notesPath.c_str());
    o.version = field(L"version: ");
    o.error = field(L"error: ");
    return o;
}

void CleanUp() {
    const std::wstring dir = UpdatesDir();
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\MacCloneSetup-*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) DeleteFileW((dir + L"\\" + fd.cFileName).c_str()); // in use: next time
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

} // namespace update
