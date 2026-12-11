#include "ical.h"

#include <winhttp.h>

#include <algorithm>
#include <map>

namespace ical {
namespace {

std::vector<std::string> Split(const std::string& s, char sep) {
    std::vector<std::string> out;
    size_t a = 0;
    for (;;) {
        const size_t b = s.find(sep, a);
        out.push_back(s.substr(a, b == std::string::npos ? std::string::npos : b - a));
        if (b == std::string::npos) break;
        a = b + 1;
    }
    return out;
}

std::string Unfold(const std::string& text) {
    // Long lines continue on the next line after a space or tab.
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\r') continue;
        if (text[i] == '\n' && i + 1 < text.size() && (text[i + 1] == ' ' || text[i + 1] == '\t')) {
            ++i;
            continue;
        }
        out += text[i];
    }
    return out;
}

std::wstring Unescape(const std::string& v) {
    std::string o;
    for (size_t i = 0; i < v.size(); ++i) {
        if (v[i] == '\\' && i + 1 < v.size()) {
            const char n = v[++i];
            o += (n == 'n' || n == 'N') ? ' ' : n;
        } else {
            o += v[i];
        }
    }
    return mc::Utf8ToWide(o);
}

// "20261211", "20261211T100000", "20261211T100000Z" -> time; allDay for the date-only form.
bool ParseTime(const std::string& v, bool& allDay, time_t& out) {
    if (v.size() < 8) return false;
    tm t = {};
    t.tm_year = std::atoi(v.substr(0, 4).c_str()) - 1900;
    t.tm_mon = std::atoi(v.substr(4, 2).c_str()) - 1;
    t.tm_mday = std::atoi(v.substr(6, 2).c_str());
    t.tm_isdst = -1;
    allDay = v.size() < 15;
    if (!allDay) {
        t.tm_hour = std::atoi(v.substr(9, 2).c_str());
        t.tm_min = std::atoi(v.substr(11, 2).c_str());
        t.tm_sec = std::atoi(v.substr(13, 2).c_str());
    }
    if (!allDay && v.size() >= 16 && v[15] == 'Z') out = _mkgmtime(&t);
    else out = mktime(&t); // a named time zone is taken as the PC's own
    return out != static_cast<time_t>(-1);
}

time_t AddDays(time_t t, int days) {
    tm l;
    localtime_s(&l, &t);
    l.tm_mday += days;
    l.tm_isdst = -1;
    return mktime(&l);
}

time_t AddMonths(time_t t, int months, bool& valid) {
    tm l;
    localtime_s(&l, &t);
    const int day = l.tm_mday;
    l.tm_mon += months;
    l.tm_isdst = -1;
    const time_t r = mktime(&l);
    valid = l.tm_mday == day; // the 31st doesn't happen in short months
    return r;
}

struct Raw {
    std::string start, end, rrule, title;
    std::vector<std::string> exdates;
};

std::map<std::string, std::string> Rule(const std::string& r) {
    std::map<std::string, std::string> m;
    for (const std::string& part : Split(r, ';')) {
        const size_t eq = part.find('=');
        if (eq != std::string::npos) m[part.substr(0, eq)] = part.substr(eq + 1);
    }
    return m;
}

void Expand(const Raw& r, time_t from, time_t to, std::vector<Event>& out) {
    Event e;
    bool allDay = false, endAllDay = false;
    if (!ParseTime(r.start, allDay, e.start)) return;
    e.allDay = allDay;
    time_t end = 0;
    if (!r.end.empty() && ParseTime(r.end, endAllDay, end) && end > e.start) e.end = end;
    else e.end = allDay ? AddDays(e.start, 1) : e.start + 3600;
    e.title = Unescape(r.title);
    if (e.title.empty()) e.title = L"(no title)";
    const time_t length = e.end - e.start;

    std::vector<time_t> skip;
    for (const std::string& x : r.exdates) {
        for (const std::string& one : Split(x, ',')) {
            bool ad;
            time_t t;
            if (ParseTime(one, ad, t)) skip.push_back(t);
        }
    }
    auto emit = [&](time_t s) {
        if (std::find(skip.begin(), skip.end(), s) != skip.end()) return;
        if (s < to && s + length > from) {
            Event c = e;
            c.start = s;
            c.end = s + length;
            out.push_back(c);
        }
    };
    if (r.rrule.empty()) {
        emit(e.start);
        return;
    }
    auto rule = Rule(r.rrule);
    const std::string freq = rule["FREQ"];
    const int interval = std::max(1, std::atoi(rule["INTERVAL"].c_str()));
    int count = rule.count("COUNT") ? std::atoi(rule["COUNT"].c_str()) : -1;
    time_t until = to;
    if (rule.count("UNTIL")) {
        bool ad;
        time_t u;
        if (ParseTime(rule["UNTIL"], ad, u)) until = std::min(to, ad ? AddDays(u, 1) : u + 1);
    }
    int made = 0;
    auto take = [&](time_t s) {
        if (s > until || (count >= 0 && made >= count)) return false;
        ++made;
        emit(s);
        return true;
    };
    if (freq == "WEEKLY") {
        // Days of the week named in BYDAY, or the start's own day.
        static const char* kDays[7] = {"SU", "MO", "TU", "WE", "TH", "FR", "SA"};
        tm l;
        localtime_s(&l, &e.start);
        std::vector<int> days;
        for (int d = 0; d < 7; ++d)
            if (rule["BYDAY"].find(kDays[d]) != std::string::npos) days.push_back(d);
        if (days.empty()) days.push_back(l.tm_wday);
        const time_t weekStart = AddDays(e.start, -l.tm_wday);
        for (int w = 0; w < 3000; w += interval) {
            bool stop = false;
            for (int d : days) {
                const time_t s = AddDays(weekStart, w * 7 + d);
                if (s < e.start) continue;
                if (!take(s)) {
                    stop = true;
                    break;
                }
            }
            if (stop || AddDays(weekStart, w * 7) > until) break;
        }
        return;
    }
    for (int i = 0; i < 5000; ++i) {
        time_t s = e.start;
        bool valid = true;
        if (freq == "DAILY") s = AddDays(e.start, i * interval);
        else if (freq == "MONTHLY") s = AddMonths(e.start, i * interval, valid);
        else if (freq == "YEARLY") s = AddMonths(e.start, i * interval * 12, valid);
        else {
            take(e.start);
            return;
        }
        if (s > until) break;
        if (valid && !take(s)) break;
    }
}

bool Get(const std::wstring& url, std::string& body, std::wstring& error) {
    URL_COMPONENTS uc = {sizeof(uc)};
    wchar_t host[256] = {}, path[4096] = {}, extra[4096] = {};
    uc.lpszHostName = host;
    uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = 4096;
    uc.lpszExtraInfo = extra;
    uc.dwExtraInfoLength = 4096;
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc) || uc.nScheme != INTERNET_SCHEME_HTTPS) {
        error = L"The calendar link must start with https://";
        return false;
    }
    HINTERNET s = WinHttpOpen(L"MacClone calendar", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) s = WinHttpOpen(L"MacClone calendar", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) return false;
    WinHttpSetTimeouts(s, 15000, 15000, 20000, 30000);
    HINTERNET c = WinHttpConnect(s, host, uc.nPort, 0);
    const std::wstring object = std::wstring(path) + extra;
    HINTERNET r = c ? WinHttpOpenRequest(c, L"GET", object.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)
                    : nullptr;
    bool ok = false;
    if (r && WinHttpSendRequest(r, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) && WinHttpReceiveResponse(r, nullptr)) {
        DWORD status = 0, len = sizeof(status);
        WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &len,
                            WINHTTP_NO_HEADER_INDEX);
        if (status == 200) {
            DWORD avail = 0;
            while (WinHttpQueryDataAvailable(r, &avail) && avail > 0 && body.size() < (16u << 20)) {
                std::string chunk(avail, '\0');
                DWORD got = 0;
                if (!WinHttpReadData(r, &chunk[0], avail, &got) || got == 0) break;
                body.append(chunk.data(), got);
            }
            ok = body.find("BEGIN:VCALENDAR") != std::string::npos;
            if (!ok) error = L"That link didn't give a calendar.";
        } else {
            error = L"The calendar link answered " + std::to_wstring(status) + L".";
        }
    } else {
        error = std::wstring(L"Couldn't reach ") + host + L".";
    }
    if (r) WinHttpCloseHandle(r);
    if (c) WinHttpCloseHandle(c);
    WinHttpCloseHandle(s);
    return ok;
}

std::wstring CacheFile(const std::wstring& url) {
    uint64_t h = 1469598103934665603ull;
    for (wchar_t ch : url) h = (h ^ static_cast<uint64_t>(ch)) * 1099511628211ull;
    wchar_t name[40];
    swprintf(name, 40, L"%016llx.ics", static_cast<unsigned long long>(h));
    return mc::DataDir() + L"\\calendar\\" + name;
}
} // namespace

std::vector<Event> Parse(const std::string& text, time_t from, time_t to) {
    std::vector<Event> out;
    Raw raw;
    bool in = false;
    int depth = 0; // skip alarms inside events
    for (const std::string& line : Split(Unfold(text), '\n')) {
        if (line == "BEGIN:VEVENT") {
            raw = Raw();
            in = true;
            depth = 0;
            continue;
        }
        if (!in) continue;
        if (line.rfind("BEGIN:", 0) == 0) ++depth;
        else if (line.rfind("END:", 0) == 0 && line != "END:VEVENT") --depth;
        if (line == "END:VEVENT") {
            in = false;
            Expand(raw, from, to, out);
            continue;
        }
        if (depth > 0) continue;
        const size_t colon = line.find(':');
        if (colon == std::string::npos) continue;
        std::string name = line.substr(0, colon);
        const size_t semi = name.find(';');
        if (semi != std::string::npos) name.resize(semi);
        const std::string value = line.substr(colon + 1);
        if (name == "DTSTART") raw.start = value;
        else if (name == "DTEND") raw.end = value;
        else if (name == "RRULE") raw.rrule = value;
        else if (name == "SUMMARY") raw.title = value;
        else if (name == "EXDATE") raw.exdates.push_back(value);
    }
    return out;
}

std::wstring HolidaysUrl(bool indonesian) {
    return std::wstring(L"https://calendar.google.com/calendar/ical/") + (indonesian ? L"id" : L"en") +
           L".indonesian%23holiday%40group.v.calendar.google.com/public/basic.ics";
}

Feed::~Feed() {
    if (thread_.joinable()) thread_.join();
}

void Feed::Set(const std::vector<std::wstring>& urls, const std::wstring& holidays, HWND notify) {
    {
        std::lock_guard<std::mutex> lock(m_);
        if (urls == urls_ && holidays == holidays_ && notify == notify_) return;
        urls_ = urls;
        holidays_ = holidays;
        notify_ = notify;
        if (urls.empty() && holidays.empty()) {
            events_.clear();
            return;
        }
    }
    Refresh();
}

void Feed::Refresh() {
    std::vector<std::wstring> urls;
    std::wstring hol;
    {
        std::lock_guard<std::mutex> lock(m_);
        if (busy_ || (urls_.empty() && holidays_.empty())) return;
        busy_ = true;
        urls = urls_;
        hol = holidays_;
    }
    if (thread_.joinable()) thread_.join();
    thread_ = std::thread([this, urls, hol] { Work(urls, hol); });
}

void Feed::Work(std::vector<std::wstring> urls, std::wstring holidays) {
    const time_t now = time(nullptr), from = now - 62 * 86400, to = now + 400 * 86400;
    std::vector<Event> all;
    std::wstring error;
    CreateDirectoryW((mc::DataDir() + L"\\calendar").c_str(), nullptr);
    std::vector<std::pair<std::wstring, bool>> list;
    for (const auto& u : urls) list.emplace_back(u, false);
    if (!holidays.empty()) list.emplace_back(holidays, true);
    for (const auto& [url, isHoliday] : list) {
        std::string body;
        std::wstring err;
        const std::wstring cache = CacheFile(url);
        if (Get(url, body, err)) {
            HANDLE f = CreateFileW(cache.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (f != INVALID_HANDLE_VALUE) {
                DWORD wrote = 0;
                WriteFile(f, body.data(), static_cast<DWORD>(body.size()), &wrote, nullptr);
                CloseHandle(f);
            }
        } else {
            // Offline or the link broke: what was read last time still shows.
            HANDLE f = CreateFileW(cache.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
            if (f != INVALID_HANDLE_VALUE) {
                LARGE_INTEGER size = {};
                GetFileSizeEx(f, &size);
                if (size.QuadPart > 0 && size.QuadPart < (16 << 20)) {
                    body.resize(static_cast<size_t>(size.QuadPart));
                    DWORD got = 0;
                    ReadFile(f, &body[0], static_cast<DWORD>(body.size()), &got, nullptr);
                    body.resize(got);
                }
                CloseHandle(f);
            }
            if (!isHoliday && !err.empty()) error = err;
            mc::Log(L"Calendar: %ls", err.c_str());
        }
        for (Event e : Parse(body, from, to)) {
            e.holiday = isHoliday;
            all.push_back(std::move(e));
        }
    }
    HWND notify;
    {
        std::lock_guard<std::mutex> lock(m_);
        events_ = std::move(all);
        error_ = error;
        busy_ = false;
        notify = notify_;
    }
    if (notify) PostMessageW(notify, WM_MC_CALENDAR, 0, 0);
}

std::wstring Feed::LastError() const {
    std::lock_guard<std::mutex> lock(m_);
    return error_;
}

std::vector<Event> Feed::Day(int year, int month, int day) const {
    tm d = {};
    d.tm_year = year - 1900;
    d.tm_mon = month - 1;
    d.tm_mday = day;
    d.tm_isdst = -1;
    const time_t a = mktime(&d), b = AddDays(a, 1);
    std::vector<Event> out;
    {
        std::lock_guard<std::mutex> lock(m_);
        for (const Event& e : events_)
            if (e.start < b && e.end > a) out.push_back(e);
    }
    std::sort(out.begin(), out.end(), [](const Event& x, const Event& y) {
        if (x.allDay != y.allDay) return x.allDay;
        return x.start < y.start;
    });
    return out;
}

void Feed::SetForTest(std::vector<Event> events) {
    std::lock_guard<std::mutex> lock(m_);
    events_ = std::move(events);
}

} // namespace ical
