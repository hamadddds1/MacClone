#include "notify.h"
#include "apps.h"

#include <shlobj.h>

#include <algorithm>
#include <cstring>
#include <map>
#include <set>
#include <wrl/client.h>

namespace notify {
namespace {

// Windows' own SQLite (winsqlite3.dll, in System32 since Windows 10). Loaded at run time so
// MacClone still starts where it is missing; functions use the WINAPI convention there.
struct Sql {
    typedef struct db_ db;
    typedef struct stmt_ stmt;
    int(WINAPI* open_v2)(const char*, db**, int, const char*) = nullptr;
    int(WINAPI* close)(db*) = nullptr;
    int(WINAPI* busy_timeout)(db*, int) = nullptr;
    int(WINAPI* prepare_v2)(db*, const char*, int, stmt**, const char**) = nullptr;
    int(WINAPI* bind_int64)(stmt*, int, long long) = nullptr;
    int(WINAPI* step)(stmt*) = nullptr;
    long long(WINAPI* column_int64)(stmt*, int) = nullptr;
    const void*(WINAPI* column_blob)(stmt*, int) = nullptr;
    const unsigned char*(WINAPI* column_text)(stmt*, int) = nullptr;
    int(WINAPI* column_bytes)(stmt*, int) = nullptr;
    int(WINAPI* finalize)(stmt*) = nullptr;
    bool ok = false;

    bool Load() {
        HMODULE m = LoadLibraryExW(L"winsqlite3.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!m) return false;
        auto get = [m](auto& fn, const char* name) {
            fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(GetProcAddress(m, name));
            return fn != nullptr;
        };
        ok = get(open_v2, "sqlite3_open_v2") && get(close, "sqlite3_close") &&
             get(busy_timeout, "sqlite3_busy_timeout") && get(prepare_v2, "sqlite3_prepare_v2") &&
             get(bind_int64, "sqlite3_bind_int64") && get(step, "sqlite3_step") &&
             get(column_int64, "sqlite3_column_int64") && get(column_blob, "sqlite3_column_blob") &&
             get(column_text, "sqlite3_column_text") && get(column_bytes, "sqlite3_column_bytes") &&
             get(finalize, "sqlite3_finalize");
        return ok;
    }
};
constexpr int kOpenReadOnly = 0x01, kOpenUri = 0x40, kRow = 100;

const wchar_t kBannersKey[] = L"Software\\MacClone\\WindowsBanners";
const wchar_t kSettingsKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Notifications\\Settings\\";
constexpr DWORD kWasMissing = 0xFFFFFFFFu;

std::wstring DbFolder() {
    wchar_t* p = nullptr;
    std::wstring out;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &p))) out = p;
    CoTaskMemFree(p);
    return out.empty() ? out : out + L"\\Microsoft\\Windows\\Notifications";
}

std::wstring Decode(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '&') { out += s[i]; continue; }
        const size_t semi = s.find(';', i);
        if (semi == std::string::npos || semi - i > 10) { out += s[i]; continue; }
        const std::string e = s.substr(i + 1, semi - i - 1);
        unsigned long cp = 0;
        if (e == "amp") out += '&';
        else if (e == "lt") out += '<';
        else if (e == "gt") out += '>';
        else if (e == "quot") out += '"';
        else if (e == "apos") out += '\'';
        else if (e.size() > 1 && e[0] == '#') {
            cp = (e[1] == 'x' || e[1] == 'X') ? strtoul(e.c_str() + 2, nullptr, 16) : strtoul(e.c_str() + 1, nullptr, 10);
            if (cp == 0 || cp > 0x10FFFF) { out += s.substr(i, semi - i + 1); i = semi; continue; }
            // UTF-8 encode.
            if (cp < 0x80) out += char(cp);
            else if (cp < 0x800) { out += char(0xC0 | (cp >> 6)); out += char(0x80 | (cp & 0x3F)); }
            else if (cp < 0x10000) { out += char(0xE0 | (cp >> 12)); out += char(0x80 | ((cp >> 6) & 0x3F)); out += char(0x80 | (cp & 0x3F)); }
            else { out += char(0xF0 | (cp >> 18)); out += char(0x80 | ((cp >> 12) & 0x3F)); out += char(0x80 | ((cp >> 6) & 0x3F)); out += char(0x80 | (cp & 0x3F)); }
        } else { out += s.substr(i, semi - i + 1); }
        i = semi;
    }
    return mc::Utf8ToWide(out);
}

std::wstring Trim(std::wstring s) {
    for (auto& c : s) if (c == L'\r' || c == L'\n' || c == L'\t') c = L' ';
    const size_t a = s.find_first_not_of(L' ');
    if (a == std::wstring::npos) return L"";
    const size_t b = s.find_last_not_of(L' ');
    s = s.substr(a, b - a + 1);
    if (s.size() > 400) s = s.substr(0, 400) + L"…";
    return s;
}

// A payload is normally UTF-8 XML; accept UTF-16 too.
std::string PayloadUtf8(const void* data, int n) {
    if (!data || n <= 0) return {};
    const auto* b = static_cast<const unsigned char*>(data);
    int zeros = 0;
    for (int i = 1; i < n && i < 64; i += 2) zeros += b[i] == 0;
    if (n >= 2 && (zeros > 8 || (b[0] == 0xFF && b[1] == 0xFE))) {
        std::wstring w(reinterpret_cast<const wchar_t*>(b), size_t(n) / 2);
        if (!w.empty() && w[0] == 0xFEFF) w.erase(0, 1);
        return mc::WideToUtf8(w);
    }
    return std::string(reinterpret_cast<const char*>(b), size_t(n));
}

bool HideableApp(const std::wstring& aumid) {
    if (aumid.empty()) return false;
    // Windows' own system toasts (battery, security, updates) keep their banners.
    return !mc::StartsWithI(aumid, L"Windows.SystemToast") && !mc::StartsWithI(aumid, L"Windows.Defender") &&
           !mc::ContainsI(aumid, L"MacClone");
}

struct AppInfo {
    std::wstring name;
    IconPixels icon;
};

// Name and icon from the Start menu's Apps folder, which knows Store apps and desktop apps alike.
AppInfo LookUpApp(const std::wstring& aumid) {
    AppInfo info;
    const std::wstring item = L"shell:AppsFolder\\" + aumid;
    Microsoft::WRL::ComPtr<IShellItem> si;
    if (SUCCEEDED(SHCreateItemFromParsingName(item.c_str(), nullptr, IID_PPV_ARGS(&si)))) {
        wchar_t* name = nullptr;
        if (SUCCEEDED(si->GetDisplayName(SIGDN_NORMALDISPLAY, &name)) && name) info.name = name;
        CoTaskMemFree(name);
        apps::LoadIcon(item, 64, info.icon);
    }
    if (info.name.empty()) {
        // e.g. "com.squirrel.Discord.Discord" -> "Discord"
        std::wstring n = aumid;
        const size_t bang = n.find(L'!');
        if (bang != std::wstring::npos) n = n.substr(bang + 1);
        const size_t dot = n.find_last_of(L".\\");
        if (dot != std::wstring::npos && dot + 1 < n.size()) n = n.substr(dot + 1);
        info.name = n;
    }
    return info;
}

} // namespace

std::vector<std::wstring> ToastTexts(const std::string& xml) {
    std::vector<std::wstring> out;
    size_t pos = 0;
    while ((pos = xml.find("<text", pos)) != std::string::npos) {
        const char after = pos + 5 < xml.size() ? xml[pos + 5] : '\0';
        if (after != '>' && after != ' ' && after != '/' && after != '\t' && after != '\n' && after != '\r') { pos += 5; continue; }
        const size_t tagEnd = xml.find('>', pos);
        if (tagEnd == std::string::npos) break;
        const std::string tag = xml.substr(pos, tagEnd - pos);
        if (!tag.empty() && tag.back() == '/') { pos = tagEnd + 1; continue; } // <text/>
        const size_t close = xml.find("</text>", tagEnd);
        if (close == std::string::npos) break;
        std::string inner = xml.substr(tagEnd + 1, close - tagEnd - 1);
        pos = close + 7;
        if (tag.find("attribution") != std::string::npos) continue; // "via Discord"
        // CDATA, then drop any nested markup.
        if (inner.rfind("<![CDATA[", 0) == 0 && inner.size() >= 12) inner = inner.substr(9, inner.size() - 12);
        else {
            std::string flat;
            bool inTag = false;
            for (char c : inner) {
                if (c == '<') inTag = true;
                else if (c == '>') inTag = false;
                else if (!inTag) flat += c;
            }
            inner.swap(flat);
        }
        std::wstring t = Trim(Decode(inner));
        if (!t.empty()) out.push_back(std::move(t));
    }
    return out;
}

Feed& Feed::Get() {
    static Feed f;
    return f;
}

void Feed::Start(HWND hwnd) {
    if (thread_.joinable()) return;
    hwnd_ = hwnd;
    stop_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    {
        std::lock_guard<std::mutex> l(mu_);
        status_ = L"Starting…";
    }
    thread_ = std::thread([this] { Thread(); });
}

void Feed::Stop() {
    if (!thread_.joinable()) return;
    SetEvent(stop_);
    thread_.join();
    CloseHandle(stop_);
    stop_ = nullptr;
    working_ = false;
    std::lock_guard<std::mutex> l(mu_);
    status_ = L"Off";
    pending_.clear();
}

std::vector<Toast> Feed::Take() {
    std::lock_guard<std::mutex> l(mu_);
    posted_ = false;
    std::vector<Toast> out;
    out.swap(pending_);
    return out;
}

std::wstring Feed::Status() const {
    std::lock_guard<std::mutex> l(mu_);
    return status_;
}

std::vector<std::wstring> Feed::KnownApps() {
    std::lock_guard<std::mutex> l(mu_);
    return known_;
}

void Feed::InjectForTest(const Toast& t) {
    {
        std::lock_guard<std::mutex> l(mu_);
        pending_.push_back(t);
    }
    if (!posted_.exchange(true)) PostMessageW(hwnd_, WM_MC_TOASTS, 0, 0);
}

void Feed::Thread() {
    auto setStatus = [this](const std::wstring& s) {
        std::lock_guard<std::mutex> l(mu_);
        status_ = s;
    };
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    std::map<std::wstring, AppInfo> appCache;
    Sql sql;
    if (!sql.Load()) {
        setStatus(L"Not available: Windows' notification reader (winsqlite3) is missing on this PC.");
        mc::Log(L"notify: winsqlite3.dll not found");
        CoUninitialize();
        return;
    }
    const std::wstring folder = DbFolder();
    const std::wstring dbPath = folder + L"\\wpndatabase.db";
    if (folder.empty() || GetFileAttributesW(dbPath.c_str()) == INVALID_FILE_ATTRIBUTES) {
        setStatus(L"Not available: Windows' notification list was not found.");
        mc::Log(L"notify: %s not found", dbPath.c_str());
        CoUninitialize();
        return;
    }
    // Read-only through a URI, so nothing in Windows' database can be changed.
    std::string uri = "file:///";
    for (char c : mc::WideToUtf8(dbPath)) {
        if (c == '\\') uri += '/';
        else if (c == '%') uri += "%25";
        else if (c == '#') uri += "%23";
        else if (c == '?') uri += "%3F";
        else uri += c;
    }
    uri += "?mode=ro";

    Sql::db* db = nullptr;
    auto openDb = [&]() -> bool {
        if (db) return true;
        if (sql.open_v2(uri.c_str(), &db, kOpenReadOnly | kOpenUri, nullptr) != 0) {
            if (db) sql.close(db);
            db = nullptr;
            return false;
        }
        sql.busy_timeout(db, 300);
        return true;
    };

    long long last = -1;
    std::set<std::wstring> known;
    int failures = 0;
    auto poll = [&]() {
        if (!openDb()) {
            if (++failures == 3) setStatus(L"Waiting: Windows' notification list is busy.");
            return;
        }
        if (last < 0) {
            Sql::stmt* st = nullptr;
            if (sql.prepare_v2(db, "SELECT IFNULL(MAX(Id),0) FROM Notification", -1, &st, nullptr) == 0 && st) {
                if (sql.step(st) == kRow) last = sql.column_int64(st, 0);
                sql.finalize(st);
            }
            if (last < 0) {
                sql.close(db);
                db = nullptr;
                if (++failures == 3) setStatus(L"Not available: Windows' notification list could not be read.");
                return;
            }
            st = nullptr;
            if (sql.prepare_v2(db, "SELECT PrimaryId FROM NotificationHandler", -1, &st, nullptr) == 0 && st) {
                while (sql.step(st) == kRow) {
                    const unsigned char* t = sql.column_text(st, 0);
                    if (t) known.insert(mc::Utf8ToWide(reinterpret_cast<const char*>(t)));
                }
                sql.finalize(st);
            }
        }
        Sql::stmt* st = nullptr;
        const char* q =
            "SELECT n.Id, h.PrimaryId, n.Payload FROM Notification n "
            "JOIN NotificationHandler h ON n.HandlerId = h.RecordId "
            "WHERE n.Id > ?1 AND n.Type = 'toast' ORDER BY n.Id LIMIT 20";
        if (sql.prepare_v2(db, q, -1, &st, nullptr) != 0 || !st) {
            sql.close(db);
            db = nullptr;
            if (++failures == 3) setStatus(L"Not available: this Windows version stores notifications differently.");
            return;
        }
        failures = 0;
        setStatus(L"Working: showing notifications from your apps.");
        working_ = true;
        sql.bind_int64(st, 1, last);
        std::vector<Toast> got;
        while (sql.step(st) == kRow) {
            last = std::max(last, sql.column_int64(st, 0));
            Toast t;
            const unsigned char* a = sql.column_text(st, 1);
            if (a) t.aumid = mc::Utf8ToWide(reinterpret_cast<const char*>(a));
            const void* blob = sql.column_blob(st, 2);
            const auto texts = ToastTexts(PayloadUtf8(blob, sql.column_bytes(st, 2)));
            if (texts.empty() || mc::ContainsI(t.aumid, L"MacClone")) continue;
            t.title = texts[0];
            for (size_t i = 1; i < texts.size() && i < 4; ++i) t.body += (t.body.empty() ? L"" : L"\n") + texts[i];
            known.insert(t.aumid);
            auto found = appCache.find(t.aumid);
            if (found == appCache.end()) found = appCache.emplace(t.aumid, LookUpApp(t.aumid)).first;
            t.app = found->second.name;
            t.icon = found->second.icon;
            got.push_back(std::move(t));
        }
        sql.finalize(st);
        if (got.empty()) return;
        {
            std::lock_guard<std::mutex> l(mu_);
            for (auto& t : got) pending_.push_back(std::move(t));
            if (pending_.size() > 30) pending_.erase(pending_.begin(), pending_.end() - 30);
            known_.assign(known.begin(), known.end());
        }
        if (!posted_.exchange(true)) PostMessageW(hwnd_, WM_MC_TOASTS, 0, 0);
    };

    poll();
    {
        std::lock_guard<std::mutex> l(mu_);
        known_.assign(known.begin(), known.end());
    }
    // Lets the app apply "Hide Windows' banners" to the apps known so far.
    if (working_ && !posted_.exchange(true)) PostMessageW(hwnd_, WM_MC_TOASTS, 0, 0);
    HANDLE change = FindFirstChangeNotificationW(folder.c_str(), FALSE,
                                                 FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE);
    for (;;) {
        HANDLE hs[2] = {stop_, change};
        const DWORD n = change != INVALID_HANDLE_VALUE ? 2 : 1;
        // The folder wakes us when a notification arrives; the 2 s poll covers missed wakes.
        const DWORD r = WaitForMultipleObjects(n, hs, FALSE, 2000);
        if (r == WAIT_OBJECT_0) break;
        if (r == WAIT_OBJECT_0 + 1) {
            FindNextChangeNotification(change);
            // Windows writes the row and its payload in a few steps; let it finish.
            if (WaitForSingleObject(stop_, 120) == WAIT_OBJECT_0) break;
        }
        poll();
    }
    if (change != INVALID_HANDLE_VALUE) FindCloseChangeNotification(change);
    if (db) sql.close(db);
    CoUninitialize();
}

// ---- Windows' own banners --------------------------------------------------------------------

void HideWindowsBanners(const std::vector<std::wstring>& aumids) {
    HKEY save = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kBannersKey, 0, nullptr, 0, KEY_READ | KEY_WRITE, nullptr, &save,
                        nullptr) != ERROR_SUCCESS)
        return;
    for (const auto& id : aumids) {
        if (!HideableApp(id)) continue;
        // Already ours: leave the saved original alone.
        if (RegQueryValueExW(save, id.c_str(), nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS) continue;
        const std::wstring path = std::wstring(kSettingsKey) + id;
        HKEY k = nullptr;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, path.c_str(), 0, nullptr, 0, KEY_READ | KEY_WRITE, nullptr, &k,
                            nullptr) != ERROR_SUCCESS)
            continue;
        DWORD old = 0, size = sizeof(old), type = 0;
        if (RegQueryValueExW(k, L"ShowBanner", nullptr, &type, reinterpret_cast<BYTE*>(&old), &size) != ERROR_SUCCESS ||
            type != REG_DWORD)
            old = kWasMissing;
        if (old == 0) { RegCloseKey(k); continue; } // the user already turned this app's banners off
        // Remember first, so a crash right after can still put it back.
        RegSetValueExW(save, id.c_str(), 0, REG_DWORD, reinterpret_cast<const BYTE*>(&old), sizeof(old));
        const DWORD off = 0;
        RegSetValueExW(k, L"ShowBanner", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&off), sizeof(off));
        RegCloseKey(k);
    }
    RegCloseKey(save);
}

void RestoreWindowsBanners() {
    HKEY save = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kBannersKey, 0, KEY_READ, &save) != ERROR_SUCCESS) return;
    for (DWORD i = 0;; ++i) {
        wchar_t name[512];
        DWORD nameLen = 512, type = 0, v = 0, size = sizeof(v);
        if (RegEnumValueW(save, i, name, &nameLen, nullptr, &type, reinterpret_cast<BYTE*>(&v), &size) != ERROR_SUCCESS)
            break;
        if (type != REG_DWORD) continue;
        const std::wstring path = std::wstring(kSettingsKey) + name;
        HKEY k = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, path.c_str(), 0, KEY_SET_VALUE, &k) != ERROR_SUCCESS) continue;
        if (v == kWasMissing) RegDeleteValueW(k, L"ShowBanner");
        else RegSetValueExW(k, L"ShowBanner", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&v), sizeof(v));
        RegCloseKey(k);
    }
    RegCloseKey(save);
    RegDeleteKeyW(HKEY_CURRENT_USER, kBannersKey);
}

bool WindowsBannersHidden() {
    HKEY save = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kBannersKey, 0, KEY_READ, &save) != ERROR_SUCCESS) return false;
    DWORD values = 0;
    RegQueryInfoKeyW(save, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, &values, nullptr, nullptr, nullptr,
                     nullptr);
    RegCloseKey(save);
    return values > 0;
}

} // namespace notify
