#include "spotlight.h"
#include "apps.h"

#include <shlobj.h>

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <deque>
#include <thread>

namespace spot {

// ---- unit conversion ---------------------------------------------------------------------------
namespace {

enum Cat { kLen, kMass, kVol, kSpeed, kTemp };
struct Unit {
    const wchar_t* names; // space separated, lower case
    const wchar_t* shown;
    Cat cat;
    double toBase;               // value * toBase = base unit (m, kg, l, m/s); temperature uses its own rule
    const wchar_t* counterpart;  // shown name of the unit to convert to when none is given
};
const Unit kUnits[] = {
    {L"mm millimeter millimeters millimetre millimetres", L"mm", kLen, 0.001, L"in"},
    {L"cm centimeter centimeters centimetre centimetres", L"cm", kLen, 0.01, L"in"},
    {L"m meter meters metre metres", L"m", kLen, 1.0, L"ft"},
    {L"km kilometer kilometers kilometre kilometres", L"km", kLen, 1000.0, L"mi"},
    {L"in inch inches \"", L"in", kLen, 0.0254, L"cm"},
    {L"ft foot feet '", L"ft", kLen, 0.3048, L"m"},
    {L"yd yard yards", L"yd", kLen, 0.9144, L"m"},
    {L"mi mile miles", L"mi", kLen, 1609.344, L"km"},
    {L"g gram grams gr", L"g", kMass, 0.001, L"oz"},
    {L"kg kilogram kilograms kilo kilos", L"kg", kMass, 1.0, L"lb"},
    {L"lb lbs pound pounds", L"lb", kMass, 0.45359237, L"kg"},
    {L"oz ounce ounces", L"oz", kMass, 0.028349523125, L"g"},
    {L"ml milliliter milliliters millilitre millilitres", L"ml", kVol, 0.001, L"fl oz"},
    {L"l liter liters litre litres", L"l", kVol, 1.0, L"gal"},
    {L"gal gallon gallons", L"gal", kVol, 3.785411784, L"l"},
    {L"floz fl.oz", L"fl oz", kVol, 0.0295735295625, L"ml"},
    {L"km/h kmh kph", L"km/h", kSpeed, 1.0 / 3.6, L"mph"},
    {L"mph", L"mph", kSpeed, 0.44704, L"km/h"},
    {L"m/s", L"m/s", kSpeed, 1.0, L"km/h"},
    {L"c °c celsius", L"°C", kTemp, 0, L"°F"},
    {L"f °f fahrenheit", L"°F", kTemp, 0, L"°C"},
    {L"k kelvin", L"K", kTemp, 0, L"°C"},
};

const Unit* FindUnit(const std::wstring& word) {
    if (word.empty()) return nullptr;
    for (const Unit& u : kUnits) {
        const std::wstring names = std::wstring(L" ") + u.names + L" ";
        if (names.find(L" " + word + L" ") != std::wstring::npos) return &u;
        if (word == mc::ToLower(u.shown)) return &u;
    }
    return nullptr;
}

double ToKelvin(const Unit& u, double v) {
    if (u.shown[1] == L'C') return v + 273.15;
    if (u.shown[1] == L'F') return (v - 32) * 5.0 / 9.0 + 273.15;
    return v;
}
double FromKelvin(const Unit& u, double k) {
    if (u.shown[1] == L'C') return k - 273.15;
    if (u.shown[1] == L'F') return (k - 273.15) * 9.0 / 5.0 + 32;
    return k;
}

std::wstring Num(double v) {
    wchar_t b[64];
    const double a = std::fabs(v);
    const int decimals = a >= 1000 ? 0 : a >= 100 ? 1 : a >= 1 ? 2 : 4;
    swprintf(b, 64, L"%.*f", decimals, v);
    std::wstring s = b;
    if (s.find(L'.') != std::wstring::npos) {
        while (!s.empty() && s.back() == L'0') s.pop_back();
        if (!s.empty() && s.back() == L'.') s.pop_back();
    }
    if (s == L"-0") s = L"0";
    return s;
}

} // namespace

bool Convert(const std::wstring& query, std::wstring& out) {
    std::wstring q = mc::ToLower(query);
    // The number.
    size_t i = 0;
    while (i < q.size() && q[i] == L' ') ++i;
    const size_t numStart = i;
    if (i < q.size() && (q[i] == L'-' || q[i] == L'+')) ++i;
    bool digits = false;
    while (i < q.size() && (iswdigit(q[i]) || q[i] == L'.' || q[i] == L',')) {
        if (iswdigit(q[i])) digits = true;
        ++i;
    }
    if (!digits) return false;
    std::wstring numText = q.substr(numStart, i - numStart);
    std::replace(numText.begin(), numText.end(), L',', L'.');
    const double v = _wtof(numText.c_str());
    // The rest: "<unit>" or "<unit> to|in|ke <unit>".
    std::vector<std::wstring> words;
    std::wstring w;
    for (; i <= q.size(); ++i) {
        const wchar_t c = i < q.size() ? q[i] : L' ';
        if (c == L' ') {
            if (!w.empty()) words.push_back(w), w.clear();
        } else w += c;
    }
    if (words.empty()) return false;
    // "fl oz" is two words.
    for (size_t k = 0; k + 1 < words.size(); ++k)
        if (words[k] == L"fl" && words[k + 1] == L"oz") words[k] = L"floz", words.erase(words.begin() + k + 1);
    const Unit* from = FindUnit(words[0]);
    if (!from) return false;
    const Unit* to = nullptr;
    if (words.size() == 1) {
        to = FindUnit(mc::ToLower(from->counterpart));
    } else if (words.size() == 3 && (words[1] == L"to" || words[1] == L"in" || words[1] == L"ke" || words[1] == L"=")) {
        to = FindUnit(words[2]);
    } else if (words.size() == 2) {
        to = FindUnit(words[1]);
    } else {
        return false;
    }
    if (!to || to == from || to->cat != from->cat) return false;
    double r;
    if (from->cat == kTemp) r = FromKelvin(*to, ToKelvin(*from, v));
    else r = v * from->toBase / to->toBase;
    out = Num(r) + (to->cat == kTemp && to->shown[0] == L'°' ? L"" : L" ") + to->shown;
    return true;
}

// ---- settings pages and commands ---------------------------------------------------------------
namespace {

struct PlaceDef {
    const wchar_t* en;
    const wchar_t* id;
    const wchar_t* keywords; // lower case, space separated
    const wchar_t* target;
    int glyph;
};
const PlaceDef kPlaces[] = {
    {L"Wi-Fi", L"Wi-Fi", L"wifi wi-fi wireless internet network jaringan hotspot", L"ms-settings:network-wifi", kGear},
    {L"Bluetooth & devices", L"Bluetooth & perangkat", L"bluetooth airpods headphones headset earbuds pair perangkat", L"ms-settings:bluetooth", kGear},
    {L"Display", L"Layar", L"display screen resolution brightness scale monitor layar kecerahan", L"ms-settings:display", kGear},
    {L"Night light", L"Lampu malam", L"night light blue light lampu malam", L"ms-settings:nightlight", kGear},
    {L"Sound", L"Suara", L"sound audio volume speaker microphone mic suara", L"ms-settings:sound", kGear},
    {L"Notifications", L"Notifikasi", L"notifications notification do not disturb focus notifikasi", L"ms-settings:notifications", kGear},
    {L"Power & battery", L"Daya & baterai", L"power battery sleep saver energy baterai daya", L"ms-settings:powersleep", kGear},
    {L"Storage", L"Penyimpanan", L"storage disk space cleanup penyimpanan", L"ms-settings:storagesense", kGear},
    {L"Installed apps", L"Aplikasi terpasang", L"apps installed uninstall programs remove aplikasi hapus", L"ms-settings:appsfeatures", kGear},
    {L"Default apps", L"Aplikasi default", L"default apps browser open with", L"ms-settings:defaultapps", kGear},
    {L"Startup apps", L"Aplikasi startup", L"startup apps boot", L"ms-settings:startupapps", kGear},
    {L"Windows Update", L"Windows Update", L"update windows update upgrade pembaruan", L"ms-settings:windowsupdate", kGear},
    {L"Wallpaper", L"Wallpaper", L"wallpaper background desktop picture personalization latar", L"ms-settings:personalization-background", kGear},
    {L"Colors", L"Warna", L"colors colour dark mode light mode accent theme warna tema", L"ms-settings:colors", kGear},
    {L"Mouse", L"Mouse", L"mouse pointer cursor scroll", L"ms-settings:mousetouchpad", kGear},
    {L"Touchpad", L"Touchpad", L"touchpad trackpad gestures", L"ms-settings:devices-touchpad", kGear},
    {L"Keyboard & language", L"Keyboard & bahasa", L"keyboard language input region bahasa", L"ms-settings:regionlanguage", kGear},
    {L"Date & time", L"Tanggal & waktu", L"date time clock timezone tanggal waktu jam", L"ms-settings:dateandtime", kGear},
    {L"Camera privacy", L"Privasi kamera", L"camera webcam privacy kamera", L"ms-settings:privacy-webcam", kGear},
    {L"Microphone privacy", L"Privasi mikrofon", L"microphone mic privacy mikrofon", L"ms-settings:privacy-microphone", kGear},
    {L"VPN", L"VPN", L"vpn", L"ms-settings:network-vpn", kGear},
    {L"Printers & scanners", L"Printer & pemindai", L"printer printers scanner print", L"ms-settings:printers", kGear},
    {L"Your account", L"Akun", L"account user profile sign in password akun", L"ms-settings:yourinfo", kGear},
    {L"Gaming", L"Game", L"gaming game mode game bar xbox", L"ms-settings:gaming-gamebar", kGear},
    {L"Control Panel", L"Control Panel", L"control panel", L"control.exe", kWindows},
    {L"Task Manager", L"Task Manager", L"task manager force quit processes taskmgr", L"taskmgr.exe", kWindows},
    {L"MacClone Settings", L"Pengaturan MacClone", L"macclone settings preferences pengaturan", L"macclone:-1", kGear},
    {L"MacClone dock settings", L"Pengaturan dock MacClone", L"dock macclone", L"macclone:2", kGear},
    {L"MacClone menu bar settings", L"Pengaturan menu bar MacClone", L"menu bar menubar macclone", L"macclone:3", kGear},
    {L"Lock Screen", L"Kunci Layar", L"lock screen kunci", L"cmd:lock", kLock},
    {L"Sleep", L"Tidur", L"sleep suspend tidur", L"cmd:sleep", kMoon},
    {L"Restart…", L"Mulai Ulang…", L"restart reboot mulai ulang", L"cmd:restart", kPower},
    {L"Shut Down…", L"Matikan…", L"shut down shutdown power off turn off matikan", L"cmd:shutdown", kPower},
    {L"Empty Trash…", L"Kosongkan Sampah…", L"empty trash recycle bin kosongkan sampah", L"cmd:trash", kTrash},
};

} // namespace

int NameScore(const std::wstring& name, const std::wstring& q) {
    if (q.empty() || name.empty()) return 0;
    if (name == q) return 400;
    if (name.compare(0, q.size(), q) == 0) return 300;
    const size_t at = name.find(q);
    if (at == std::wstring::npos) return 0;
    const wchar_t before = name[at - 1];
    if (before == L' ' || before == L'-' || before == L'_' || before == L'.' || before == L'(') return 200;
    return q.size() >= 3 ? 100 : 0; // "ab" inside a word matches too much
}

std::vector<Place> Places(const std::wstring& query, size_t max) {
    std::wstring q = mc::ToLower(query);
    while (!q.empty() && q.back() == L' ') q.pop_back();
    std::vector<Place> out;
    if (q.size() < 2) return out;
    for (const PlaceDef& d : kPlaces) {
        int s = std::max(NameScore(mc::ToLower(d.en), q), NameScore(mc::ToLower(d.id), q));
        // Keywords: the query starts one of them, or the whole query is a keyword phrase.
        const std::wstring kw = std::wstring(L" ") + d.keywords + L" ";
        if (kw.find(L" " + q) != std::wstring::npos) s = std::max(s, 180);
        if (s <= 0) continue;
        Place p;
        p.title = mc::T(d.id, d.en);
        const std::wstring t = d.target;
        p.sub = t.rfind(L"cmd:", 0) == 0                                              ? mc::T(L"Perintah", L"Command")
                : t.rfind(L"macclone:", 0) == 0                                       ? L"MacClone"
                : t.rfind(L"ms-settings:", 0) == 0                                    ? mc::T(L"Pengaturan Windows", L"Windows Settings")
                                                                                      : L"Windows";
        p.target = t;
        p.glyph = d.glyph;
        p.score = s;
        out.push_back(p);
    }
    std::stable_sort(out.begin(), out.end(), [](const Place& a, const Place& b) { return a.score > b.score; });
    if (out.size() > max) out.resize(max);
    return out;
}

// ---- files -------------------------------------------------------------------------------------
namespace {

std::wstring Known(REFKNOWNFOLDERID id) {
    PWSTR p = nullptr;
    std::wstring out;
    if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_DONT_VERIFY, nullptr, &p)) && p) out = p;
    CoTaskMemFree(p);
    return out;
}

bool SkipDir(const std::wstring& lowerName) {
    static const wchar_t* skip[] = {L"node_modules", L"appdata", L"$recycle.bin", L"__pycache__", L"site-packages",
                                    L"bin", L"obj", L"build", L"dist", L"vendor", L"cache", L"temp", L"tmp"};
    if (lowerName.empty() || lowerName[0] == L'.' || lowerName[0] == L'$') return true;
    for (const wchar_t* s : skip)
        if (lowerName == s) return true;
    return false;
}

int Recency(const FILETIME& ft) {
    FILETIME nowFt;
    GetSystemTimeAsFileTime(&nowFt);
    const auto u = [](const FILETIME& f) { return (static_cast<uint64_t>(f.dwHighDateTime) << 32) | f.dwLowDateTime; };
    const uint64_t now = u(nowFt), t = u(ft);
    if (t > now) return 40;
    const double days = (now - t) / (10000000.0 * 86400.0);
    return days < 2 ? 60 : days < 7 ? 40 : days < 30 ? 20 : days < 365 ? 5 : 0;
}

std::wstring FolderLabel(const std::wstring& path) {
    const size_t slash = path.find_last_of(L'\\');
    std::wstring dir = slash == std::wstring::npos ? L"" : path.substr(0, slash);
    const std::wstring home = Known(FOLDERID_Profile);
    if (!home.empty() && dir.size() >= home.size() && !_wcsnicmp(dir.c_str(), home.c_str(), home.size()))
        dir = L"~" + dir.substr(home.size());
    return dir;
}

} // namespace

std::vector<std::wstring> DefaultRoots() {
    std::vector<std::wstring> r;
    for (const KNOWNFOLDERID* id : {&FOLDERID_Desktop, &FOLDERID_Downloads, &FOLDERID_Documents, &FOLDERID_Pictures,
                                    &FOLDERID_Videos, &FOLDERID_Music}) {
        const std::wstring p = Known(*id);
        if (!p.empty() && std::find(r.begin(), r.end(), p) == r.end()) r.push_back(p);
    }
    return r;
}

std::vector<FileHit> SearchFolders(const std::vector<std::wstring>& roots, const std::wstring& q, const std::atomic<bool>* cancel,
                                   size_t max) {
    std::vector<FileHit> hits;
    if (q.size() < 2) return hits;
    const ULONGLONG start = GetTickCount64();
    size_t seen = 0;
    const size_t kBudget = 25000;
    auto consider = [&](const std::wstring& name, const std::wstring& path, bool dir, const FILETIME& ft, int bonus) {
        const int s = NameScore(mc::ToLower(name), q);
        if (s <= 0) return;
        FileHit h;
        h.name = name;
        h.path = path;
        h.dir = dir;
        h.score = s + Recency(ft) + bonus - static_cast<int>(std::min<size_t>(name.size(), 60) / 4) - (dir ? 10 : 0);
        hits.push_back(std::move(h));
    };
    // Recently opened files first: Windows keeps a shortcut to each in the Recent folder.
    const std::wstring recent = roots.empty() ? L"" : Known(FOLDERID_Recent);
    if (!recent.empty() && roots == DefaultRoots()) {
        WIN32_FIND_DATAW fd;
        HANDLE f = FindFirstFileExW((recent + L"\\*.lnk").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr,
                                    FIND_FIRST_EX_LARGE_FETCH);
        if (f != INVALID_HANDLE_VALUE) {
            do {
                std::wstring n = fd.cFileName;
                n.resize(n.size() - 4); // ".lnk"
                if (NameScore(mc::ToLower(n), q) <= 0) continue;
                const std::wstring target = apps::ShortcutTarget(recent + L"\\" + fd.cFileName);
                if (target.empty() || GetFileAttributesW(target.c_str()) == INVALID_FILE_ATTRIBUTES) continue;
                const DWORD a = GetFileAttributesW(target.c_str());
                consider(target.substr(target.find_last_of(L'\\') + 1), target, (a & FILE_ATTRIBUTE_DIRECTORY) != 0, fd.ftLastWriteTime, 80);
            } while (FindNextFileW(f, &fd) && !(cancel && *cancel));
            FindClose(f);
        }
    }
    // Then the user's folders, breadth first, a few levels deep.
    std::deque<std::pair<std::wstring, int>> todo;
    for (const auto& r : roots) todo.emplace_back(r, 0);
    while (!todo.empty() && seen < kBudget && GetTickCount64() - start < 450) {
        if (cancel && *cancel) return {};
        const auto [dir, depth] = todo.front();
        todo.pop_front();
        WIN32_FIND_DATAW fd;
        HANDLE f = FindFirstFileExW((dir + L"\\*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
        if (f == INVALID_HANDLE_VALUE) continue;
        do {
            ++seen;
            const std::wstring n = fd.cFileName;
            if (n == L"." || n == L"..") continue;
            if (fd.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) continue;
            const bool isDir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
            if (!isDir && (mc::EndsWithI(n, L".lnk") || mc::EndsWithI(n, L".ini") || mc::EndsWithI(n, L".tmp"))) continue;
            const std::wstring path = dir + L"\\" + n;
            consider(n, path, isDir, fd.ftLastWriteTime, 0);
            if (isDir && depth < 4 && !(fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && !SkipDir(mc::ToLower(n)))
                todo.emplace_back(path, depth + 1);
        } while (FindNextFileW(f, &fd));
        FindClose(f);
    }
    std::sort(hits.begin(), hits.end(), [](const FileHit& a, const FileHit& b) { return a.score > b.score; });
    std::vector<FileHit> out;
    for (auto& h : hits) {
        if (std::any_of(out.begin(), out.end(), [&](const FileHit& o) { return !_wcsicmp(o.path.c_str(), h.path.c_str()); })) continue;
        h.folder = FolderLabel(h.path);
        out.push_back(std::move(h));
        if (out.size() >= max) break;
    }
    // Windows' own icon for each (the file type's, or the folder's).
    for (auto& h : out) {
        if (cancel && *cancel) return {};
        apps::LoadIcon(h.path, 40, h.icon);
    }
    return out;
}

void FileSearch::Start(const std::wstring& q, HWND notify, UINT msg) {
    auto job = std::make_shared<Job>();
    job->q = q;
    auto st = s_;
    {
        std::lock_guard<std::mutex> lock(st->mu);
        if (st->current) st->current->cancel = true;
        st->current = job;
        st->ready = false;
    }
    // The thread holds the shared state, so it may outlive the launcher safely.
    std::thread([st, job, notify, msg] {
        SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        // A short pause first: typing a word starts one search, not one per letter.
        Sleep(90);
        std::vector<FileHit> hits;
        if (!job->cancel) hits = SearchFolders(DefaultRoots(), job->q, &job->cancel, 3);
        CoUninitialize();
        if (job->cancel) return;
        {
            std::lock_guard<std::mutex> lock(st->mu);
            if (st->current != job) return;
            st->done = std::move(hits);
            st->doneFor = job->q;
            st->ready = true;
        }
        PostMessageW(notify, msg, 0, 0);
    }).detach();
}

void FileSearch::Cancel() {
    std::lock_guard<std::mutex> lock(s_->mu);
    if (s_->current) s_->current->cancel = true;
    s_->current.reset();
    s_->ready = false;
}

bool FileSearch::Take(std::vector<FileHit>& out, std::wstring* forQuery) {
    std::lock_guard<std::mutex> lock(s_->mu);
    if (!s_->ready) return false;
    out = std::move(s_->done);
    if (forQuery) *forQuery = s_->doneFor;
    s_->ready = false;
    return true;
}

std::vector<FileHit> FileSearch::RunForTest(const std::vector<std::wstring>& roots, const std::wstring& q) {
    return SearchFolders(roots, q, nullptr, 3);
}

} // namespace spot
