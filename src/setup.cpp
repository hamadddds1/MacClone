#include "setup.h"

#include "app.h"
#include "config.h"
#include "guard.h"
#include "imm.h"
#include "recovery.h"
#include "taskbar.h"

#include <shlobj.h>
#include <shobjidl.h>
#include <taskschd.h>
#include <tlhelp32.h>

#include <atomic>
#include <cmath>
#include <mutex>
#include <thread>

using namespace ui;

namespace setup {

namespace {

const wchar_t kAppKey[] = L"Software\\MacClone";
const wchar_t kUninstKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\MacClone";
const wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
const wchar_t kManifestName[] = L"install-manifest.txt";
const wchar_t kExeName[] = L"MacClone.exe";

bool HasArg(const std::wstring& cmd, const wchar_t* a) { return cmd.find(a) != std::wstring::npos; }

std::wstring ArgAfter(const std::wstring& cmd, const wchar_t* a) {
    size_t p = cmd.find(a);
    if (p == std::wstring::npos) return L"";
    p += wcslen(a);
    while (p < cmd.size() && cmd[p] == L' ') ++p;
    if (p >= cmd.size()) return L"";
    if (cmd[p] == L'"') {
        const size_t e = cmd.find(L'"', p + 1);
        return cmd.substr(p + 1, e == std::wstring::npos ? std::wstring::npos : e - p - 1);
    }
    const size_t e = cmd.find(L' ', p);
    return cmd.substr(p, e == std::wstring::npos ? std::wstring::npos : e - p);
}

std::wstring Known(REFKNOWNFOLDERID id) {
    PWSTR p = nullptr;
    std::wstring s;
    if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &p)) && p) s = p;
    CoTaskMemFree(p);
    return s;
}

std::wstring Env(const wchar_t* name) {
    wchar_t buf[MAX_PATH * 2] = {};
    GetEnvironmentVariableW(name, buf, static_cast<DWORD>(std::size(buf)));
    return buf;
}

std::wstring DefaultInstallDir() {
    std::wstring base = Known(FOLDERID_UserProgramFiles);
    if (base.empty()) base = Env(L"LOCALAPPDATA") + L"\\Programs";
    return base + L"\\MacClone";
}
std::wstring StartMenuDir() { return Known(FOLDERID_Programs) + L"\\MacClone"; }
std::wstring DesktopLink() { return Known(FOLDERID_Desktop) + L"\\MacClone.lnk"; }
std::wstring RoamingData() {
    std::wstring b = Known(FOLDERID_RoamingAppData);
    return b.empty() ? L"" : b + L"\\MacClone";
}
std::wstring LocalData() {
    std::wstring b = Known(FOLDERID_LocalAppData);
    return b.empty() ? L"" : b + L"\\MacClone";
}

bool Exists(const std::wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }
bool IsDir(const std::wstring& p) {
    const DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

std::wstring Lower(std::wstring s) {
    for (auto& c : s) c = static_cast<wchar_t>(towlower(c));
    return s;
}

bool KeyExists(const wchar_t* key) {
    HKEY k = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, key, 0, KEY_READ, &k) != ERROR_SUCCESS) return false;
    RegCloseKey(k);
    return true;
}

bool ValueExists(const wchar_t* key, const wchar_t* name) {
    return RegGetValueW(HKEY_CURRENT_USER, key, name, RRF_RT_ANY, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
}

std::wstring ReadString(const wchar_t* key, const wchar_t* name) {
    wchar_t buf[1024] = {};
    DWORD size = sizeof(buf);
    if (RegGetValueW(HKEY_CURRENT_USER, key, name, RRF_RT_REG_SZ, nullptr, buf, &size) != ERROR_SUCCESS) return L"";
    return buf;
}

void SetString(HKEY k, const wchar_t* name, const std::wstring& v) {
    RegSetValueExW(k, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(v.c_str()), static_cast<DWORD>((v.size() + 1) * sizeof(wchar_t)));
}
void SetDword(HKEY k, const wchar_t* name, DWORD v) {
    RegSetValueExW(k, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&v), sizeof(v));
}

// Deletes a folder and everything in it. Only ever called with MacClone's own data folders,
// whose paths are built here from a known folder plus "\MacClone", never from text read anywhere.
void DeleteTree(const std::wstring& dir, std::vector<std::wstring>* removed) {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileExW((dir + L"\\*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, 0);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            const std::wstring n = fd.cFileName;
            if (n == L"." || n == L"..") continue;
            const std::wstring full = dir + L"\\" + n;
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !(fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
                DeleteTree(full, removed);
            } else {
                SetFileAttributesW(full.c_str(), FILE_ATTRIBUTE_NORMAL);
                if (DeleteFileW(full.c_str()) && removed) removed->push_back(full);
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    if (RemoveDirectoryW(dir.c_str()) && removed) removed->push_back(dir + L"\\");
}

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return L"";
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), &w[0], n);
    return w;
}

bool WriteUtf8(const std::wstring& path, const std::wstring& text) {
    const std::string u = mc::WideToUtf8(text);
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD w = 0;
    const bool ok = WriteFile(f, u.data(), static_cast<DWORD>(u.size()), &w, nullptr) && w == u.size();
    CloseHandle(f);
    return ok;
}

std::wstring ReadUtf8(const std::wstring& path) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return L"";
    LARGE_INTEGER size = {};
    GetFileSizeEx(f, &size);
    std::string s(static_cast<size_t>(std::min<LONGLONG>(size.QuadPart, 1 << 20)), '\0');
    DWORD r = 0;
    if (!s.empty()) ReadFile(f, &s[0], static_cast<DWORD>(s.size()), &r, nullptr);
    CloseHandle(f);
    s.resize(r);
    return Utf8ToWide(s);
}

bool MakeLink(const std::wstring& lnk, const std::wstring& target, const std::wstring& args, int iconIndex,
              const std::wstring& desc) {
    ComPtr<IShellLinkW> l;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&l)))) return false;
    l->SetPath(target.c_str());
    l->SetArguments(args.c_str());
    l->SetWorkingDirectory(mc::DirOf(target).c_str());
    l->SetIconLocation(target.c_str(), iconIndex);
    l->SetDescription(desc.c_str());
    ComPtr<IPersistFile> pf;
    if (FAILED(l.As(&pf))) return false;
    return SUCCEEDED(pf->Save(lnk.c_str(), TRUE));
}

// Every MacClone process whose exe is `exe` (other than this one): asked to quit first, then ended.
void EndProcessesOf(const std::wstring& exe) {
    const std::wstring want = Lower(exe);
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return;
    PROCESSENTRY32W pe = {sizeof(pe)};
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
        if (pe.th32ProcessID == GetCurrentProcessId()) continue;
        if (Lower(pe.szExeFile) != L"macclone.exe") continue;
        HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pe.th32ProcessID);
        if (!p) continue;
        wchar_t path[MAX_PATH * 2] = {};
        DWORD n = static_cast<DWORD>(std::size(path));
        if (QueryFullProcessImageNameW(p, 0, path, &n) && Lower(path) == want) {
            TerminateProcess(p, 0);
            WaitForSingleObject(p, 2000);
        }
        CloseHandle(p);
    }
    CloseHandle(snap);
}

// Removes scheduled tasks whose name starts with "MacClone" from the root task folder.
// MacClone itself never creates one; this only cleans up after older or hand-made versions.
int DeleteScheduledTasks(std::vector<std::wstring>* removed) {
    ComPtr<ITaskService> svc;
    if (FAILED(CoCreateInstance(CLSID_TaskScheduler, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&svc)))) return -1;
    VARIANT empty;
    VariantInit(&empty);
    if (FAILED(svc->Connect(empty, empty, empty, empty))) return -1;
    ComPtr<ITaskFolder> root;
    BSTR rootName = SysAllocString(L"\\");
    const HRESULT hr = svc->GetFolder(rootName, &root);
    SysFreeString(rootName);
    if (FAILED(hr) || !root) return -1;
    ComPtr<IRegisteredTaskCollection> tasks;
    if (FAILED(root->GetTasks(TASK_ENUM_HIDDEN, &tasks)) || !tasks) return -1;
    LONG count = 0;
    tasks->get_Count(&count);
    std::vector<std::wstring> names;
    for (LONG i = 1; i <= count; ++i) {
        ComPtr<IRegisteredTask> t;
        VARIANT idx;
        VariantInit(&idx);
        idx.vt = VT_I4;
        idx.lVal = i;
        if (FAILED(tasks->get_Item(idx, &t)) || !t) continue;
        BSTR name = nullptr;
        if (SUCCEEDED(t->get_Name(&name)) && name) {
            if (_wcsnicmp(name, L"MacClone", 8) == 0) names.push_back(name);
            SysFreeString(name);
        }
    }
    int n = 0;
    for (const auto& name : names) {
        BSTR b = SysAllocString(name.c_str());
        if (SUCCEEDED(root->DeleteTask(b, 0))) {
            ++n;
            if (removed) removed->push_back(L"Task Scheduler: " + name);
        }
        SysFreeString(b);
    }
    return n;
}

bool taskbar_hidden_check() {
    HWND t = taskbar::ExplorerTray();
    return t && !IsWindowVisible(t);
}

// ---- the work ---------------------------------------------------------------------------------

struct Options {
    bool autostart = true;
    bool desktop = false;
    bool demo = false; // screenshots: walk through the steps without changing anything
};

struct Progress {
    std::atomic<int> step{0};      // steps finished
    std::atomic<bool> done{false};
    std::atomic<bool> ok{true};
    std::mutex mu;
    std::wstring error;
    std::vector<std::wstring> removed;   // uninstall: what was removed
    std::vector<std::wstring> leftovers; // uninstall: what could not be removed
    std::wstring dir;
};

const wchar_t* InstallStepText(int i) {
    switch (i) {
    case 0: return mc::T(L"Menutup MacClone yang sedang jalan", L"Closing MacClone if it's running");
    case 1: return mc::T(L"Menyalin MacClone", L"Copying MacClone");
    case 2: return mc::T(L"Membuat shortcut di Start", L"Adding shortcuts to Start");
    case 3: return mc::T(L"Mendaftarkan ke Windows", L"Registering with Windows");
    default: return mc::T(L"Menyimpan catatan pemasangan", L"Saving the install record");
    }
}
const int kInstallSteps = 5;

const wchar_t* UninstallStepText(int i) {
    switch (i) {
    case 0: return mc::T(L"Menutup MacClone", L"Closing MacClone");
    case 1: return mc::T(L"Memulihkan taskbar dan pengaturan Windows", L"Restoring the taskbar and Windows settings");
    case 2: return mc::T(L"Menghapus shortcut dan start-up", L"Removing shortcuts and start-up");
    case 3: return mc::T(L"Menghapus file app, pengaturan dan log", L"Removing app files, settings and logs");
    case 4: return mc::T(L"Membersihkan registry", L"Cleaning the registry");
    default: return mc::T(L"Memeriksa tidak ada yang tersisa", L"Checking nothing is left");
    }
}
const int kUninstallSteps = 6;

bool Install(const Options& o, Progress& pr) {
    if (o.demo) {
        for (int i = 0; i < kInstallSteps; ++i) {
            Sleep(450);
            pr.step = i + 1;
        }
        return true;
    }
    const HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    std::vector<std::wstring> manifest;
    auto fail = [&](const std::wstring& what) {
        std::lock_guard<std::mutex> l(pr.mu);
        pr.error = what;
        pr.ok = false;
        return false;
    };
    const std::wstring dir = DefaultInstallDir(), exe = dir + L"\\" + kExeName;
    pr.dir = dir;

    // 1. A running MacClone keeps its exe locked.
    EndRunningMacClone();
    EndProcessesOf(exe);
    pr.step = 1;

    // 2. The app itself.
    const std::wstring parent = mc::DirOf(dir);
    if (!IsDir(parent) && CreateDirectoryW(parent.c_str(), nullptr)) manifest.push_back(L"D " + parent);
    if (!IsDir(dir)) {
        if (!CreateDirectoryW(dir.c_str(), nullptr)) {
            if (SUCCEEDED(co)) CoUninitialize();
            return fail(mc::T(L"Folder pemasangan tidak bisa dibuat: ", L"Could not create the install folder: ") + dir);
        }
    }
    manifest.push_back(L"D " + dir);
    HRSRC res = FindResourceW(nullptr, L"PAYLOAD", RT_RCDATA);
    HGLOBAL g = res ? LoadResource(nullptr, res) : nullptr;
    const void* data = g ? LockResource(g) : nullptr;
    const DWORD size = res ? SizeofResource(nullptr, res) : 0;
    if (!data || !size) {
        if (SUCCEEDED(co)) CoUninitialize();
        return fail(mc::T(L"Isi installer rusak. Coba unduh ulang MacCloneSetup.exe.", L"The installer is damaged. Download MacCloneSetup.exe again."));
    }
    const std::wstring tmp = exe + L".new";
    HANDLE f = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD written = 0;
    const bool wrote = f != INVALID_HANDLE_VALUE && WriteFile(f, data, size, &written, nullptr) && written == size;
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    if (!wrote || !MoveFileExW(tmp.c_str(), exe.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(tmp.c_str());
        if (SUCCEEDED(co)) CoUninitialize();
        return fail(mc::T(L"MacClone.exe tidak bisa ditulis. Pastikan MacClone sudah ditutup, lalu coba lagi.",
                          L"Could not write MacClone.exe. Make sure MacClone is closed and try again."));
    }
    manifest.push_back(L"F " + exe);
    pr.step = 2;

    // 3. Shortcuts.
    const std::wstring sm = StartMenuDir();
    if (!IsDir(sm)) CreateDirectoryW(sm.c_str(), nullptr);
    manifest.push_back(L"D " + sm);
    struct Lnk {
        std::wstring path, args, desc;
        int icon;
    };
    std::vector<Lnk> links = {
        {sm + L"\\MacClone.lnk", L"", L"MacClone", 0},
        {sm + mc::T(L"\\MacClone - Pulihkan Taskbar.lnk", L"\\MacClone - Restore Taskbar.lnk"), L"--restore-taskbar",
         mc::T(L"Menutup MacClone dan memunculkan lagi taskbar Windows", L"Closes MacClone and brings the Windows taskbar back"), 1},
        {sm + mc::T(L"\\Hapus MacClone.lnk", L"\\Uninstall MacClone.lnk"), L"--uninstall",
         mc::T(L"Menghapus MacClone dari komputer ini", L"Removes MacClone from this PC"), 0},
    };
    if (o.desktop) links.push_back({DesktopLink(), L"", L"MacClone", 0});
    for (const auto& l : links)
        if (MakeLink(l.path, exe, l.args, l.icon, l.desc)) manifest.push_back(L"F " + l.path);
    pr.step = 3;

    // 4. Registry: Apps & features entry, MacClone's own key, start with Windows.
    HKEY k = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kUninstKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &k, nullptr) == ERROR_SUCCESS) {
        SYSTEMTIME st;
        GetLocalTime(&st);
        wchar_t date[16];
        swprintf(date, 16, L"%04d%02d%02d", st.wYear, st.wMonth, st.wDay);
        SetString(k, L"DisplayName", L"MacClone");
        SetString(k, L"DisplayVersion", MACCLONE_VERSION);
        SetString(k, L"Publisher", L"MacClone");
        SetString(k, L"DisplayIcon", exe + L",0");
        SetString(k, L"InstallLocation", dir);
        SetString(k, L"InstallDate", date);
        SetString(k, L"UninstallString", L"\"" + exe + L"\" --uninstall");
        SetString(k, L"QuietUninstallString", L"\"" + exe + L"\" --uninstall --quiet");
        SetDword(k, L"NoModify", 1);
        SetDword(k, L"NoRepair", 1);
        SetDword(k, L"EstimatedSize", size / 1024 + 1);
        RegCloseKey(k);
        manifest.push_back(std::wstring(L"K HKCU\\") + kUninstKey);
    }
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kAppKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &k, nullptr) == ERROR_SUCCESS) {
        SetString(k, L"InstallDir", dir);
        SetString(k, L"InstalledVersion", MACCLONE_VERSION);
        RegCloseKey(k);
        manifest.push_back(std::wstring(L"K HKCU\\") + kAppKey);
    }
    startup::Set(o.autostart, exe);
    if (o.autostart) manifest.push_back(std::wstring(L"V HKCU\\") + kRunKey + L"|MacClone");
    pr.step = 4;

    // 5. The record the uninstaller works from.
    const std::wstring mf = dir + L"\\" + kManifestName;
    manifest.push_back(L"F " + mf);
    std::wstring text = L"# MacClone " MACCLONE_VERSION L" install record. The uninstaller removes everything listed here.\r\n"
                        L"# D = folder, F = file, K = registry key, V = registry value (key|name).\r\n";
    for (const auto& m : manifest) text += m + L"\r\n";
    WriteUtf8(mf, text);
    pr.step = 5;
    if (SUCCEEDED(co)) CoUninitialize();
    return true;
}

bool Uninstall(const std::wstring& dirIn, const Options& o, Progress& pr) {
    if (o.demo) {
        const wchar_t* fake[] = {L"%LOCALAPPDATA%\\Programs\\MacClone\\MacClone.exe", L"%LOCALAPPDATA%\\Programs\\MacClone\\install-manifest.txt",
                                 L"%LOCALAPPDATA%\\Programs\\MacClone\\", L"Start\\MacClone\\MacClone.lnk",
                                 L"Start\\MacClone\\MacClone - Restore Taskbar.lnk", L"Start\\MacClone\\Uninstall MacClone.lnk",
                                 L"%APPDATA%\\MacClone\\macclone.ini", L"%APPDATA%\\MacClone\\logs\\macclone.log", L"%APPDATA%\\MacClone\\",
                                 L"HKCU\\...\\Run: MacClone", L"HKCU\\Software\\MacClone", L"HKCU\\...\\Uninstall\\MacClone"};
        for (int i = 0; i < kUninstallSteps; ++i) {
            Sleep(420);
            pr.step = i + 1;
        }
        std::lock_guard<std::mutex> l(pr.mu);
        for (auto* s : fake) pr.removed.push_back(s);
        return true;
    }
    const HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    std::vector<std::wstring> removed;
    std::wstring dir = dirIn;
    if (dir.empty()) dir = ReadString(kAppKey, L"InstallDir");
    if (dir.empty()) dir = DefaultInstallDir();
    const std::wstring exe = dir + L"\\" + kExeName;
    pr.dir = dir;

    // Read the record before anything is removed.
    std::vector<std::pair<wchar_t, std::wstring>> entries;
    {
        const std::wstring text = ReadUtf8(dir + L"\\" + kManifestName);
        size_t p = 0;
        while (p < text.size()) {
            size_t e = text.find(L'\n', p);
            if (e == std::wstring::npos) e = text.size();
            std::wstring line = text.substr(p, e - p);
            p = e + 1;
            while (!line.empty() && (line.back() == L'\r' || line.back() == L' ')) line.pop_back();
            if (line.size() > 2 && line[1] == L' ' && line[0] != L'#') entries.push_back({line[0], line.substr(2)});
        }
    }

    // 1. Close MacClone.
    EndRunningMacClone();
    EndProcessesOf(exe);
    pr.step = 1;

    // 2. Put Windows back (reads what to restore from HKCU\Software\MacClone, so before it goes).
    recovery::RestoreSystem();
    recovery::RestoreNotifications();
    pr.step = 2;

    // 3. Start-up entry, scheduled tasks, shortcuts.
    if (ValueExists(kRunKey, L"MacClone")) {
        startup::Set(false, L"");
        if (!ValueExists(kRunKey, L"MacClone")) removed.push_back(std::wstring(L"HKCU\\") + kRunKey + L" : MacClone");
    }
    DeleteScheduledTasks(&removed);
    const std::wstring sm = StartMenuDir();
    std::vector<std::wstring> links = {sm + L"\\MacClone.lnk", sm + L"\\MacClone - Pulihkan Taskbar.lnk",
                                       sm + L"\\MacClone - Restore Taskbar.lnk", sm + L"\\Hapus MacClone.lnk",
                                       sm + L"\\Uninstall MacClone.lnk", DesktopLink(),
                                       Known(FOLDERID_Startup) + L"\\MacClone.lnk"};
    for (const auto& e : entries)
        if (e.first == L'F' && Lower(e.second).size() > 4 && Lower(e.second).rfind(L".lnk") == e.second.size() - 4)
            links.push_back(e.second);
    for (const auto& l : links)
        if (Exists(l) && DeleteFileW(l.c_str())) removed.push_back(l);
    if (IsDir(sm) && RemoveDirectoryW(sm.c_str())) removed.push_back(sm + L"\\");
    pr.step = 3;

    // 4. The app's files (only those it installed) and its data folders.
    std::vector<std::wstring> files = {exe, exe + L".new", exe + L".old", dir + L"\\" + kManifestName};
    const std::wstring lowerDir = Lower(dir) + L"\\";
    for (const auto& e : entries)
        if (e.first == L'F' && Lower(e.second).compare(0, lowerDir.size(), lowerDir) == 0) files.push_back(e.second);
    for (const auto& f : files)
        if (Exists(f) && !IsDir(f)) {
            SetFileAttributesW(f.c_str(), FILE_ATTRIBUTE_NORMAL);
            if (DeleteFileW(f.c_str())) removed.push_back(f);
        }
    if (IsDir(dir) && RemoveDirectoryW(dir.c_str())) removed.push_back(dir + L"\\");
    // Folders the installer created (such as %LOCALAPPDATA%\Programs on a new PC), only if now empty.
    for (const auto& e : entries)
        if (e.first == L'D' && IsDir(e.second) && RemoveDirectoryW(e.second.c_str())) removed.push_back(e.second + L"\\");
    for (const std::wstring& data : {RoamingData(), LocalData()})
        if (!data.empty() && IsDir(data)) DeleteTree(data, &removed);
    pr.step = 4;

    // 5. Registry.
    for (const auto& e : entries)
        if (e.first == L'V') {
            const size_t bar = e.second.find(L'|');
            if (bar == std::wstring::npos || e.second.compare(0, 5, L"HKCU\\") != 0) continue;
            const std::wstring key = e.second.substr(5, bar - 5), name = e.second.substr(bar + 1);
            if (Lower(name).find(L"macclone") == std::wstring::npos) continue; // only our own values
            HKEY k = nullptr;
            if (RegOpenKeyExW(HKEY_CURRENT_USER, key.c_str(), 0, KEY_SET_VALUE, &k) == ERROR_SUCCESS) {
                if (RegDeleteValueW(k, name.c_str()) == ERROR_SUCCESS) removed.push_back(e.second);
                RegCloseKey(k);
            }
        }
    for (const wchar_t* key : {kAppKey, kUninstKey})
        if (KeyExists(key) && RegDeleteTreeW(HKEY_CURRENT_USER, key) == ERROR_SUCCESS && RegDeleteKeyW(HKEY_CURRENT_USER, key) != ERROR_ACCESS_DENIED)
            removed.push_back(std::wstring(L"HKCU\\") + key);
    pr.step = 5;

    // 6. Check that nothing is left.
    std::vector<std::wstring> left;
    for (const auto& l : links)
        if (Exists(l)) left.push_back(l);
    for (const auto& f : files)
        if (Exists(f)) left.push_back(f);
    if (IsDir(sm)) left.push_back(sm + L"\\");
    if (IsDir(dir)) left.push_back(dir + mc::T(L"\\ (masih berisi file lain, jadi dibiarkan)", L"\\ (still holds other files, so it was left)"));
    for (const std::wstring& data : {RoamingData(), LocalData()})
        if (!data.empty() && Exists(data)) left.push_back(data + L"\\");
    for (const wchar_t* key : {kAppKey, kUninstKey})
        if (KeyExists(key)) left.push_back(std::wstring(L"HKCU\\") + key);
    if (ValueExists(kRunKey, L"MacClone")) left.push_back(std::wstring(L"HKCU\\") + kRunKey + L" : MacClone");
    if (taskbar_hidden_check()) left.push_back(mc::T(L"Taskbar Windows masih tersembunyi", L"The Windows taskbar is still hidden"));
    pr.step = 6;
    {
        std::lock_guard<std::mutex> l(pr.mu);
        pr.removed = std::move(removed);
        pr.leftovers = std::move(left);
        pr.ok = pr.leftovers.empty();
    }
    if (SUCCEEDED(co)) CoUninitialize();
    return pr.ok;
}


// ---- the window ------------------------------------------------------------------------------

const float kCardW = 560, kCardH = 404, kMargin = 34;
const UINT WM_SETUP_SHOT = WM_APP + 50;

enum Page { kWelcome = 0, kWorking = 1, kDone = 2, kFailed = 3 };
enum Ids : int { kIdClose = 1, kIdPrimary, kIdSecondary, kIdAutostart, kIdDesktop, kIdLaunch, kIdList };

class SetupWindow : public ImmSurface {
public:
    SetupWindow(bool uninstall, std::wstring dir) : uninstall_(uninstall), dir_(std::move(dir)) {}

    bool Create(const Options& o) {
        opt_ = o;
        update_ = !uninstall_ && !ReadString(kAppKey, L"InstallDir").empty();
        if (!CreateWindowFor(L"MacClone.Setup", WS_EX_APPWINDOW, WS_POPUP, nullptr,
                             uninstall_ ? L"Uninstall MacClone" : L"MacClone Setup"))
            return false;
        scale_ = App::Get().MonitorScale();
        const RECT mon = App::Get().MonitorRect();
        const int w = static_cast<int>((kCardW + 2 * kMargin) * scale_), h = static_cast<int>((kCardH + 2 * kMargin) * scale_);
        SetBounds(mon.left + (mon.right - mon.left - w) / 2, mon.top + (mon.bottom - mon.top - h) * 9 / 20, w, h);
        UpdateScale();
        const int m = static_cast<int>(kMargin * scale_);
        SetHitRects({RECT{m, m, w - m, h - m}});
        UseGlassRegion();
        HICON icon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1));
        SendMessageW(hwnd_, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(icon));
        SendMessageW(hwnd_, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(icon));
        opened_ = mc::Now();
        GoTo(kWelcome);
        Show(true, true);
        AnimateOpen(0.94f, w / 2.0f, h / 2.0f, 0.28f, 10);
        SetForegroundWindow(hwnd_);
        return true;
    }

    // Screenshots for the tests: walks through every page, saving each one.
    void StartShots(const std::wstring& dir) {
        shotDir_ = dir;
        std::thread([h = hwnd_] {
            // (time ms, action): 0..3 save a page, 10 presses the main button.
            const int plan[][2] = {{1500, 0}, {1800, 10}, {2900, 1}, {6400, 2}, {8000, 3}};
            int last = 0;
            for (const auto& p : plan) {
                Sleep(p[0] - last);
                last = p[0];
                PostMessageW(h, WM_SETUP_SHOT, p[1], 0);
            }
        }).detach();
    }

protected:
    void DrawUI(ID2D1DeviceContext* dc) override;
    void OnClick(int id) override;
    bool OnKey(WPARAM vk) override;
    void OnWheel(float notches) override {
        scroll_ = std::max(0.0f, scroll_ - notches * 40);
        Repaint();
    }
    bool ExtraAnimating() override {
        const double now = mc::Now();
        return page_ == kWorking || now - pageStart_ < 1.6 || now - opened_ < 1.2;
    }
    void OnHidden() override { App::Get().Quit(exit_); }
    LRESULT HandleMore(UINT m, WPARAM w, LPARAM l) override {
        if (m == WM_SETUP_SHOT) {
            Shot(static_cast<int>(w));
            return 0;
        }
        if (m == WM_CLOSE) {
            if (page_ != kWorking) Finish();
            return 0;
        }
        return ImmSurface::HandleMore(m, w, l);
    }

private:
    void GoTo(int page) {
        page_ = page;
        pageStart_ = mc::Now();
        scroll_ = 0;
        Repaint();
    }
    void Start() {
        GoTo(kWorking);
        shown_ = 0;
        lastReveal_ = mc::Now();
        std::thread([this] {
            if (uninstall_) Uninstall(dir_, opt_, pr_);
            else Install(opt_, pr_);
            pr_.done = true;
            PostMessageW(hwnd_, WM_NULL, 0, 0);
        }).detach();
    }
    void Finish() {
        if (closing_) return;
        if (page_ == kDone && !uninstall_ && launch_ && !opt_.demo) {
            const std::wstring exe = (pr_.dir.empty() ? DefaultInstallDir() : pr_.dir) + L"\\" + kExeName;
            STARTUPINFOW si = {sizeof(si)};
            PROCESS_INFORMATION pi = {};
            std::wstring line = L"\"" + exe + L"\"";
            if (CreateProcessW(exe.c_str(), &line[0], nullptr, nullptr, FALSE, 0, nullptr, mc::DirOf(exe).c_str(), &si, &pi)) {
                CloseHandle(pi.hThread);
                CloseHandle(pi.hProcess);
            }
        }
        exit_ = page_ == kDone ? 0 : (page_ == kWelcome ? 2 : 1);
        AnimateClose(0.96f, 0.18f, 6);
    }
    void Shot(int i) {
        if (i == 10) {
            if (page_ == kWelcome) Start(); // as if the main button had been pressed
            return;
        }
        const wchar_t* names[] = {L"welcome", L"working", L"done", L"done-later"};
        Render(mc::Now(), 0.016f);
        SaveFramePng(shotDir_ + L"\\" + (uninstall_ ? L"uninstall-" : L"install-") + names[i] + L".png");
        if (i == 3) {
            exit_ = 0;
            App::Get().Quit(0);
        }
    }
    void PrimaryButton(ID2D1DeviceContext* dc, const D2D1_RECT_F& r, const std::wstring& text, bool danger);
    void SecondaryButton(ID2D1DeviceContext* dc, const D2D1_RECT_F& r, const std::wstring& text);
    void DrawCard(ID2D1DeviceContext* dc, const D2D1_RECT_F& card, double now);
    void DrawSteps(ID2D1DeviceContext* dc, float x, float y, float t);
    void DrawSuccess(ID2D1DeviceContext* dc, float cx, float cy, float t, bool ok);
    void DrawHeroIcon(ID2D1DeviceContext* dc, float cx, float cy, float size, float t);

    bool uninstall_;
    std::wstring dir_;
    Options opt_;
    bool update_ = false;
    bool launch_ = true;
    int page_ = kWelcome;
    double pageStart_ = 0, opened_ = 0, lastReveal_ = 0;
    int shown_ = 0; // steps shown as finished (revealed one by one so each can be read)
    Progress pr_;
    float scroll_ = 0;
    int exit_ = 2;
    std::wstring shotDir_;
    glass::Cache cache_;
};

// A dark card of its own (not see-through), lit from the top by a slow, soft color glow.
void SetupWindow::DrawCard(ID2D1DeviceContext* dc, const D2D1_RECT_F& card, double now) {
    const float rad = 20;
    DrawGlass(dc, cache_, card, rad, true, 0.5f); // the soft shadow around the card
    auto base = Gradient(dc, D2D1::Point2F(0, card.top), D2D1::Point2F(0, card.bottom), Rgba(28, 29, 36, 0.97f), Rgba(14, 15, 19, 0.98f));
    if (base) dc->FillRoundedRectangle(D2D1::RoundedRect(card, rad, rad), base.Get());
    // Color light across the top, drifting slowly, fading to the card's own dark further down.
    // Plain gradients inside the card's own rounded shape: nothing can spill past its corners.
    {
        const float w = card.right - card.left;
        const float drift = static_cast<float>(std::sin(now * 0.35)) * w * 0.10f;
        const D2D1_COLOR_F c0 = uninstall_ ? Rgba(255, 70, 90) : Rgba(60, 120, 255);
        const D2D1_COLOR_F c1 = uninstall_ ? Rgba(255, 150, 60) : Rgba(160, 80, 255);
        // Shapes that all start at the card's top edge and end lower and lower: where they
        // overlap (near the top) the color is strongest, so it fades smoothly downward.
        const int n = 32;
        const float h = (card.bottom - card.top) * 0.62f;
        auto hue = Gradient(dc, D2D1::Point2F(card.left + w * 0.05f + drift, 0), D2D1::Point2F(card.right - w * 0.05f + drift, 0),
                            Alpha(c0, 0.022f), Alpha(c1, 0.020f));
        for (int i = 0; i < n && hue; ++i) {
            const float k = 1.0f - static_cast<float>(i) / n;
            FillHalfRounded(dc, D2D1::RectF(card.left, card.top, card.right, card.top + h * k), rad, hue.Get(), true);
        }
    }
    // Edge: a light hairline that fades toward the bottom.
    auto rim = Gradient(dc, D2D1::Point2F(0, card.top), D2D1::Point2F(0, card.bottom), Rgba(255, 255, 255, 0.16f), Rgba(255, 255, 255, 0.05f));
    if (rim) dc->DrawRoundedRectangle(D2D1::RoundedRect(Inset(card, 0.5f, 0.5f), rad, rad), rim.Get(), 1.0f);
}

void SetupWindow::PrimaryButton(ID2D1DeviceContext* dc, const D2D1_RECT_F& r, const std::wstring& text, bool danger) {
    const bool hov = HitArea(kIdPrimary, r);
    const float h = Anim(9101, hov ? 1.0f : 0.0f, 18.0f);
    const float p = Spring(9102, Pressed(kIdPrimary) ? 1.0f : 0.0f, 34.0f, 0.8f);
    const float k = 1.0f - 0.035f * p;
    const float cx = (r.left + r.right) / 2, cy = (r.top + r.bottom) / 2;
    const D2D1_RECT_F b = D2D1::RectF(cx - (r.right - r.left) / 2 * k, cy - (r.bottom - r.top) / 2 * k, cx + (r.right - r.left) / 2 * k,
                                      cy + (r.bottom - r.top) / 2 * k);
    const float rad = (b.bottom - b.top) / 2;
    const D2D1_COLOR_F c0 = danger ? Rgba(255, 92, 92) : Rgba(76, 140, 255), c1 = danger ? Rgba(220, 48, 70) : Rgba(118, 84, 255);
    // A soft glow under the button that grows on hover.
    FillRR(dc, Inset(b, -3 - 3 * h, -3 - 3 * h), rad + 4, Alpha(danger ? c1 : c0, 0.10f + 0.14f * h));
    auto g = Gradient(dc, D2D1::Point2F(b.left, b.top), D2D1::Point2F(b.right, b.bottom), c0, c1);
    if (g) dc->FillRoundedRectangle(D2D1::RoundedRect(b, rad, rad), g.Get());
    auto sheen = Gradient(dc, D2D1::Point2F(0, b.top), D2D1::Point2F(0, b.bottom), Rgba(255, 255, 255, 0.22f + 0.08f * h), Rgba(255, 255, 255, 0));
    if (sheen) dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(b.left, b.top, b.right, (b.top + b.bottom) / 2 + 2), rad, rad), sheen.Get());
    StrokeRR(dc, Inset(b, 0.5f, 0.5f), rad, Rgba(255, 255, 255, 0.18f));
    Text(dc, text, b, 13.5f, Rgba(255, 255, 255), kCenter, DWRITE_FONT_WEIGHT_SEMI_BOLD);
}

void SetupWindow::SecondaryButton(ID2D1DeviceContext* dc, const D2D1_RECT_F& r, const std::wstring& text) {
    const bool hov = HitArea(kIdSecondary, r);
    const float h = Anim(9103, hov ? 1.0f : 0.0f, 18.0f);
    const float p = Spring(9104, Pressed(kIdSecondary) ? 1.0f : 0.0f, 34.0f, 0.8f);
    const D2D1_RECT_F b = Inset(r, (r.right - r.left) * 0.0175f * p, (r.bottom - r.top) * 0.0175f * p);
    const float rad = (b.bottom - b.top) / 2;
    FillRR(dc, b, rad, Rgba(255, 255, 255, 0.07f + 0.06f * h));
    StrokeRR(dc, Inset(b, 0.5f, 0.5f), rad, Rgba(255, 255, 255, 0.10f + 0.06f * h));
    Text(dc, text, b, 13.5f, Rgba(255, 255, 255, 0.86f + 0.14f * h), kCenter, DWRITE_FONT_WEIGHT_MEDIUM);
}

void SetupWindow::DrawHeroIcon(ID2D1DeviceContext* dc, float cx, float cy, float size, float t) {
    // Pops in with a soft overshoot, then rests.
    const float k = mc::EaseOutBack(mc::Clamp(t / 0.7f, 0, 1));
    const float s = size * (0.7f + 0.3f * k);
    const float a = mc::Clamp(t / 0.35f, 0, 1);
    {
        // A slowly breathing glow behind the icon.
        const float breathe = 0.85f + 0.15f * static_cast<float>(std::sin(mc::Now() * 1.6));
        const D2D1_COLOR_F gc = uninstall_ ? Rgba(255, 80, 90, 0.42f * a * breathe) : Rgba(90, 110, 255, 0.46f * a * breathe);
        SoftGlow(dc, cx, cy + s * 0.10f, s * 0.80f, s * 0.80f, Alpha(gc, 0.6f));
    }
    if (a < 1) dc->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::IdentityMatrix(), a), nullptr);
    IconMacClone(dc, D2D1::RectF(cx - s / 2, cy - s / 2, cx + s / 2, cy + s / 2));
    if (uninstall_) {
        const float r = s * 0.17f, bx = cx + s * 0.36f, by = cy + s * 0.36f;
        FillCircle(dc, bx, by, r + 2.5f, Rgba(20, 21, 27));
        FillCircle(dc, bx, by, r, Th().danger);
        Line(dc, D2D1::Point2F(bx - r * 0.5f, by), D2D1::Point2F(bx + r * 0.5f, by), Rgba(255, 255, 255), 2.2f);
    }
    if (a < 1) dc->PopLayer();
}

void SetupWindow::DrawSteps(ID2D1DeviceContext* dc, float x, float y, float t) {
    const auto& th = Th();
    const int n = uninstall_ ? kUninstallSteps : kInstallSteps;
    for (int i = 0; i < n; ++i) {
        const float rowY = y + i * 30;
        const float appear = mc::EaseOutCubic(mc::Clamp((t - i * 0.06f) / 0.3f, 0, 1));
        const float cx = x + 9, cy = rowY + 10 + (1 - appear) * 6;
        const bool done = i < shown_, current = i == shown_;
        if (done) {
            const float k = mc::Clamp(Anim(500 + i, 1.0f, 9.0f), 0, 1);
            FillCircle(dc, cx, cy, 9 * (0.6f + 0.4f * mc::EaseOutBack(k)), Alpha(th.accent, appear));
            GCheck(dc, D2D1::RectF(cx - 7, cy - 7, cx + 7, cy + 7), Alpha(th.onAccent, appear * k));
        } else if (current) {
            StrokeRR(dc, D2D1::RectF(cx - 8.5f, cy - 8.5f, cx + 8.5f, cy + 8.5f), 8.5f, Alpha(th.text3, 0.35f * appear), 1.6f);
            const float spin = static_cast<float>(std::fmod(mc::Now() * 360.0, 360.0));
            ArcStroke(dc, cx, cy, 8.5f, -spin, -spin + 100, Alpha(th.accent, appear), 2.0f);
        } else {
            StrokeRR(dc, D2D1::RectF(cx - 8.5f, cy - 8.5f, cx + 8.5f, cy + 8.5f), 8.5f, Alpha(th.text3, 0.45f * appear), 1.4f);
        }
        const D2D1_COLOR_F c = done ? th.text : current ? th.text : th.text3;
        Text(dc, uninstall_ ? UninstallStepText(i) : InstallStepText(i), D2D1::RectF(x + 28, cy - 10, x + 400, cy + 10), 13,
             Alpha(c, appear), kLeft, current ? DWRITE_FONT_WEIGHT_MEDIUM : DWRITE_FONT_WEIGHT_NORMAL);
    }
}

void SetupWindow::DrawSuccess(ID2D1DeviceContext* dc, float cx, float cy, float t, bool ok) {
    const auto& th = Th();
    const D2D1_COLOR_F c = ok ? Rgba(52, 199, 89) : Rgba(255, 159, 10);
    const float r = 30;
    const float ring = mc::EaseOutCubic(mc::Clamp(t / 0.55f, 0, 1));
    FillCircle(dc, cx, cy, r * (0.85f + 0.15f * ring), Alpha(c, 0.14f * ring));
    ArcStroke(dc, cx, cy, r, 90, 90 - 359.9f * ring, c, 3.0f);
    const float k = mc::EaseOutCubic(mc::Clamp((t - 0.35f) / 0.45f, 0, 1));
    if (k <= 0) return;
    if (ok) {
        // The check draws itself: short stroke, then the long one.
        const D2D1_POINT_2F a = D2D1::Point2F(cx - 12, cy + 1), b = D2D1::Point2F(cx - 3.5f, cy + 10), e = D2D1::Point2F(cx + 13, cy - 9);
        const float k1 = mc::Clamp(k / 0.4f, 0, 1), k2 = mc::Clamp((k - 0.4f) / 0.6f, 0, 1);
        Line(dc, a, D2D1::Point2F(a.x + (b.x - a.x) * k1, a.y + (b.y - a.y) * k1), c, 3.6f);
        if (k2 > 0) Line(dc, b, D2D1::Point2F(b.x + (e.x - b.x) * k2, b.y + (e.y - b.y) * k2), c, 3.6f);
    } else {
        Line(dc, D2D1::Point2F(cx, cy - 12), D2D1::Point2F(cx, cy - 12 + 15 * k), c, 3.6f);
        if (k > 0.8f) FillCircle(dc, cx, cy + 11, 2.2f, c);
    }
    (void)th;
}

void SetupWindow::DrawUI(ID2D1DeviceContext* dc) {
    const auto& th = Th();
    const double now = mc::Now();
    const D2D1_RECT_F card = D2D1::RectF(kMargin, kMargin, Dw() - kMargin, Dh() - kMargin);
    DrawCard(dc, card, now);

    // Reveal finished steps one at a time, at most one every 0.28 s, so each can be read.
    if (page_ == kWorking) {
        const int real = pr_.step.load();
        if (shown_ < real && now - lastReveal_ > 0.28) {
            ++shown_;
            lastReveal_ = now;
        }
        const int n = uninstall_ ? kUninstallSteps : kInstallSteps;
        if (pr_.done && (shown_ >= n || !pr_.ok) && now - lastReveal_ > 0.45) {
            if (!pr_.ok && !uninstall_) GoTo(kFailed);
            else GoTo(kDone);
        }
    }

    // Close dot, macOS-style, top left.
    const bool canClose = page_ != kWorking;
    const float dx = card.left + 20, dy = card.top + 20;
    if (canClose) {
        const bool hov = HitArea(kIdClose, D2D1::RectF(dx - 9, dy - 9, dx + 9, dy + 9));
        FillCircle(dc, dx, dy, 6.5f, Rgba(255, 95, 87));
        if (hov) GClose(dc, D2D1::RectF(dx - 5, dy - 5, dx + 5, dy + 5), Rgba(110, 20, 15, 0.9f));
    } else {
        FillCircle(dc, dx, dy, 6.5f, th.dark ? Rgba(255, 255, 255, 0.18f) : Rgba(0, 0, 0, 0.14f));
    }

    // Page content slides in from the right and fades.
    const float t = static_cast<float>(now - pageStart_);
    const float e = mc::EaseOutCubic(mc::Clamp(t / 0.38f, 0, 1));
    const bool layer = e < 1;
    D2D1_MATRIX_3X2_F base;
    dc->GetTransform(&base);
    if (layer) {
        dc->SetTransform(D2D1::Matrix3x2F::Translation((1 - e) * 26, 0) * base);
        dc->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::IdentityMatrix(), e), nullptr);
    }
    const float cx = (card.left + card.right) / 2;
    const float bw = 128, bh = 36, by = card.bottom - 26 - bh;
    const D2D1_RECT_F prim = D2D1::RectF(card.right - 26 - bw, by, card.right - 26, by + bh);
    const D2D1_RECT_F sec = D2D1::RectF(prim.left - 12 - 104, by, prim.left - 12, by + bh);

    if (page_ == kWelcome) {
        DrawHeroIcon(dc, cx, card.top + 82, 84, static_cast<float>(now - opened_));
        if (!uninstall_) {
            Text(dc, update_ ? L"Update MacClone" : L"Install MacClone", D2D1::RectF(card.left, card.top + 136, card.right, card.top + 168),
                 24, Rgba(255, 255, 255), kCenter, DWRITE_FONT_WEIGHT_SEMI_BOLD, false, true);
            Text(dc, L"A dock, menu bar, Control Center and launcher for Windows  \x00B7  Version " MACCLONE_VERSION,
                 D2D1::RectF(card.left + 30, card.top + 170, card.right - 30, card.top + 190), 12.5f, Rgba(255, 255, 255, 0.55f), kCenter);
            // Options, as switches in a panel.
            const D2D1_RECT_F box = D2D1::RectF(card.left + 44, card.top + 208, card.right - 44, card.top + 296);
            FillRR(dc, box, 14, Rgba(255, 255, 255, 0.05f));
            StrokeRR(dc, Inset(box, 0.5f, 0.5f), 14, Rgba(255, 255, 255, 0.08f));
            dc->FillRectangle(D2D1::RectF(box.left + 16, box.top + 44, box.right - 16, box.top + 44.6f), Gfx::Get().Brush(Rgba(255, 255, 255, 0.07f)));
            struct Opt {
                int id;
                const wchar_t* label;
                bool on;
            } opts[2] = {{kIdAutostart, L"Start MacClone when I sign in to Windows", opt_.autostart},
                         {kIdDesktop, L"Add a MacClone icon to the desktop", opt_.desktop}};
            for (int i = 0; i < 2; ++i) {
                const float ry = box.top + 4 + i * 44;
                const D2D1_RECT_F row = D2D1::RectF(box.left + 4, ry, box.right - 4, ry + 40);
                Row(dc, opts[i].id, row, 11);
                Text(dc, opts[i].label, D2D1::RectF(row.left + 14, ry, row.right - 70, ry + 40), 13.5f, Rgba(255, 255, 255, 0.92f));
                Toggle(dc, opts[i].id, D2D1::RectF(row.right - 54, ry + 9, row.right - 14, ry + 31), opts[i].on);
            }
            Text(dc, L"Installs for this Windows account only, no admin needed:  " + DefaultInstallDir(),
                 D2D1::RectF(card.left + 40, card.top + 304, card.right - 40, card.top + 322), 11, Rgba(255, 255, 255, 0.38f), kCenter);
            SecondaryButton(dc, sec, L"Cancel");
            PrimaryButton(dc, prim, update_ ? L"Update" : L"Install", false);
        } else {
            Text(dc, L"Remove MacClone?", D2D1::RectF(card.left, card.top + 136, card.right, card.top + 168), 24, Rgba(255, 255, 255), kCenter,
                 DWRITE_FONT_WEIGHT_SEMI_BOLD, false, true);
            Text(dc,
                 L"This removes the app, its settings and logs, its shortcuts and its start-up entry. The Windows taskbar and any "
                 L"Windows setting MacClone changed are put back as they were.",
                 D2D1::RectF(card.left + 60, card.top + 180, card.right - 60, card.top + 250), 13.5f, Rgba(255, 255, 255, 0.62f), kCenter,
                 DWRITE_FONT_WEIGHT_NORMAL, true);
            Text(dc, L"Nothing outside MacClone's own files is touched.", D2D1::RectF(card.left + 40, card.top + 262, card.right - 40, card.top + 282),
                 11.5f, Rgba(255, 255, 255, 0.38f), kCenter);
            SecondaryButton(dc, sec, L"Cancel");
            PrimaryButton(dc, prim, L"Remove", true);
        }
    } else if (page_ == kWorking) {
        // A small icon with a ring that fills as the steps finish.
        const int n = uninstall_ ? kUninstallSteps : kInstallSteps;
        const float target = static_cast<float>(shown_) / n;
        const float prog = Anim(400, target, 7.0f);
        const float ix = card.left + 74, iy = card.top + 84;
        const D2D1_COLOR_F ringC = uninstall_ ? Rgba(255, 90, 100) : Rgba(96, 130, 255);
        ArcStroke(dc, ix, iy, 38, 0, 359.9f, Rgba(255, 255, 255, 0.08f), 4.0f);
        if (prog > 0.002f) ArcStroke(dc, ix, iy, 38, 90, 90 - 359.9f * prog, ringC, 4.0f);
        DrawHeroIcon(dc, ix, iy, 48, 10);
        Text(dc, uninstall_ ? L"Removing MacClone…" : (update_ ? L"Updating MacClone…" : L"Installing MacClone…"),
             D2D1::RectF(card.left + 132, card.top + 60, card.right - 30, card.top + 90), 21, Rgba(255, 255, 255), kLeft,
             DWRITE_FONT_WEIGHT_SEMI_BOLD, false, true);
        wchar_t pct[32];
        swprintf(pct, 32, L"%d%%", static_cast<int>(prog * 100 + 0.5f));
        Text(dc, pct, D2D1::RectF(card.left + 132, card.top + 90, card.right - 30, card.top + 108), 12.5f, Rgba(255, 255, 255, 0.55f));
        DrawSteps(dc, card.left + 64, card.top + 150, t);
        // A thin glowing bar along the bottom of the card.
        const D2D1_RECT_F track = D2D1::RectF(card.left + 40, card.bottom - 34, card.right - 40, card.bottom - 30);
        FillRR(dc, track, 2, Rgba(255, 255, 255, 0.08f));
        if (prog > 0.002f) {
            const D2D1_RECT_F fill = D2D1::RectF(track.left, track.top, track.left + (track.right - track.left) * prog, track.bottom);
            auto g = Gradient(dc, D2D1::Point2F(track.left, 0), D2D1::Point2F(track.right, 0), uninstall_ ? Rgba(255, 120, 80) : Rgba(76, 140, 255),
                              uninstall_ ? Rgba(255, 70, 100) : Rgba(160, 90, 255));
            FillRR(dc, Inset(fill, -2, -2), 4, Alpha(ringC, 0.18f));
            if (g) dc->FillRoundedRectangle(D2D1::RoundedRect(fill, 2, 2), g.Get());
        }
    } else if (page_ == kDone || page_ == kFailed) {
        bool ok = page_ == kDone;
        std::vector<std::wstring> removed, left;
        if (uninstall_) {
            std::lock_guard<std::mutex> l(pr_.mu);
            removed = pr_.removed;
            left = pr_.leftovers;
            ok = left.empty();
        }
        DrawSuccess(dc, cx, card.top + 80, t, ok);
        std::wstring title, body;
        if (!uninstall_ && ok) {
            title = update_ ? L"MacClone is up to date" : L"MacClone is installed";
            body = L"While MacClone runs, the Windows taskbar is hidden. To get it back at any time, press Ctrl+Alt+Shift+M "
                   L"or open “MacClone - Restore Taskbar” from Start.";
        } else if (!uninstall_) {
            std::lock_guard<std::mutex> l(pr_.mu);
            title = L"MacClone couldn't be installed";
            body = pr_.error + L"  Nothing was changed in Windows.";
        } else if (ok) {
            title = L"MacClone is removed";
            wchar_t b[160];
            swprintf(b, 160, L"%d items removed and nothing is left. The taskbar and Windows settings are back as they were.",
                     static_cast<int>(removed.size()));
            body = b;
        } else {
            title = L"MacClone is mostly removed";
            wchar_t b[160];
            swprintf(b, 160, L"%d items removed. %d couldn't be removed; they're listed below.", static_cast<int>(removed.size()),
                     static_cast<int>(left.size()));
            body = b;
        }
        const float ta = mc::Clamp((t - 0.25f) / 0.4f, 0, 1);
        Text(dc, title, D2D1::RectF(card.left, card.top + 128, card.right, card.top + 160), 22, Alpha(Rgba(255, 255, 255), ta), kCenter,
             DWRITE_FONT_WEIGHT_SEMI_BOLD, false, true);
        Text(dc, body, D2D1::RectF(card.left + 56, card.top + 164, card.right - 56, card.top + 218), 13, Alpha(Rgba(255, 255, 255, 0.62f), ta),
             kCenter, DWRITE_FONT_WEIGHT_NORMAL, true);
        if (uninstall_) {
            // What was removed (and anything left), scrollable.
            const D2D1_RECT_F box = D2D1::RectF(card.left + 34, card.top + 222, card.right - 34, by - 16);
            HitArea(kIdList, box);
            FillRR(dc, box, 12, Rgba(255, 255, 255, 0.05f));
            StrokeRR(dc, Inset(box, 0.5f, 0.5f), 12, Rgba(255, 255, 255, 0.07f));
            dc->PushAxisAlignedClip(Inset(box, 2, 2), D2D1_ANTIALIAS_MODE_ALIASED);
            std::vector<std::pair<std::wstring, bool>> lines;
            for (const auto& s : left) lines.push_back({s, false});
            for (const auto& s : removed) lines.push_back({s, true});
            const float lh = 17;
            const float maxScroll = std::max(0.0f, lines.size() * lh + 12 - (box.bottom - box.top));
            scroll_ = std::min(scroll_, maxScroll);
            for (size_t i = 0; i < lines.size(); ++i) {
                const float ly = box.top + 6 + i * lh - scroll_;
                if (ly + lh < box.top || ly > box.bottom) continue;
                const float la = mc::Clamp((t - 0.45f - i * 0.03f) / 0.25f, 0, 1);
                const D2D1_COLOR_F mark = lines[i].second ? Rgba(52, 199, 89) : Rgba(255, 159, 10);
                FillCircle(dc, box.left + 14, ly + lh / 2, 3, Alpha(mark, la));
                Text(dc, lines[i].first, D2D1::RectF(box.left + 26, ly, box.right - 10, ly + lh), 11, Alpha(th.text2, la));
            }
            dc->PopAxisAlignedClip();
        } else if (ok) {
            const float ry = card.top + 238;
            const D2D1_RECT_F row = D2D1::RectF(cx - 140, ry, cx + 140, ry + 42);
            FillRR(dc, row, 12, Rgba(255, 255, 255, 0.05f * ta));
            Row(dc, kIdLaunch, row, 12);
            Text(dc, L"Open MacClone now", D2D1::RectF(row.left + 16, ry, row.right - 64, ry + 42), 13.5f, Alpha(Rgba(255, 255, 255, 0.92f), ta));
            Toggle(dc, kIdLaunch, D2D1::RectF(row.right - 54, ry + 10, row.right - 14, ry + 32), launch_);
        }
        PrimaryButton(dc, prim, ok || uninstall_ ? L"Done" : L"Close", false);
    }
    if (layer) {
        dc->PopLayer();
        dc->SetTransform(base);
    }
}

void SetupWindow::OnClick(int id) {
    switch (id) {
    case kIdClose:
    case kIdSecondary:
        if (page_ != kWorking) Finish();
        break;
    case kIdPrimary:
        if (page_ == kWelcome) Start();
        else if (page_ != kWorking) Finish();
        break;
    case kIdAutostart:
        opt_.autostart = !opt_.autostart;
        break;
    case kIdDesktop:
        opt_.desktop = !opt_.desktop;
        break;
    case kIdLaunch:
        launch_ = !launch_;
        break;
    }
    Repaint();
}

bool SetupWindow::OnKey(WPARAM vk) {
    if (vk == VK_RETURN) {
        OnClick(kIdPrimary);
        return true;
    }
    if (vk == VK_ESCAPE) {
        if (page_ != kWorking) Finish();
        return true;
    }
    return false;
}

std::unique_ptr<SetupWindow> g_window;

int RunWindow(bool uninstall, const std::wstring& dir, const Options& o, const std::wstring& cmd) {
    const std::wstring shots = ArgAfter(cmd, L"--shots");
    if (!App::Get().InitTool(!shots.empty() || HasArg(cmd, L"--layered"))) return 3;
    App::Get().ForceDark();
    g_window = std::make_unique<SetupWindow>(uninstall, dir);
    if (!g_window->Create(o)) return 3;
    if (!shots.empty()) g_window->StartShots(shots);
    const int code = App::Get().RunTool();
    g_window.reset();
    return code;
}

void WriteReport(const std::wstring& path, bool ok, const Progress& pr, bool uninstall) {
    if (path.empty()) return;
    std::wstring t = uninstall ? L"MacClone uninstall\r\n" : L"MacClone install\r\n";
    t += ok ? L"result: ok\r\n" : L"result: failed\r\n";
    t += L"version: " MACCLONE_VERSION L"\r\n";
    t += L"dir: " + pr.dir + L"\r\n";
    if (!pr.error.empty()) t += L"error: " + pr.error + L"\r\n";
    for (const auto& r : pr.removed) t += L"removed: " + r + L"\r\n";
    for (const auto& r : pr.leftovers) t += L"left: " + r + L"\r\n";
    WriteUtf8(path, t);
}

} // namespace

bool HasPayload() { return FindResourceW(nullptr, L"PAYLOAD", RT_RCDATA) != nullptr; }

void EndRunningMacClone() {
    if (HWND g = guard::FindGuard()) {
        PostMessageW(g, WM_MC_COMMAND, MC_CMD_QUIT, 0);
        for (int i = 0; i < 50 && guard::FindGuard(); ++i) Sleep(100);
    }
    if (HWND s = guard::FindShell()) {
        PostMessageW(s, WM_MC_COMMAND, MC_CMD_QUIT, 0);
        for (int i = 0; i < 50 && guard::FindShell(); ++i) Sleep(100);
    }
}

int RunInstaller(const std::wstring& cmd) {
    mc::SetNoDisk(true);
    Options o;
    o.autostart = !HasArg(cmd, L"--no-autostart");
    o.desktop = HasArg(cmd, L"--desktop");
    o.demo = HasArg(cmd, L"--shots");
    // MacClone's own updater (--update): keep the choices made when MacClone was first installed.
    const bool updating = HasArg(cmd, L"--update");
    if (updating) {
        o.autostart = startup::IsEnabled();
        o.desktop = Exists(DesktopLink());
    }
    if (HasArg(cmd, L"--quiet")) {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        Progress pr;
        const bool ok = Install(o, pr);
        WriteReport(ArgAfter(cmd, L"--report"), ok, pr, false);
        // After an update MacClone always comes back: the new one, or the old one if this failed.
        if ((ok || updating) && HasArg(cmd, L"--launch")) {
            const std::wstring dir = pr.dir.empty() ? DefaultInstallDir() : pr.dir;
            const std::wstring exe = dir + L"\\" + kExeName;
            if (Exists(exe)) ShellExecuteW(nullptr, nullptr, exe.c_str(), nullptr, dir.c_str(), SW_SHOWNORMAL);
        }
        return ok ? 0 : 1;
    }
    int code = RunWindow(false, L"", o, cmd);
    if (o.demo) {
        // Screenshots: the uninstaller's pages too.
        App::Get().ResetQuit();
        code = RunWindow(true, L"", o, cmd);
    }
    return code;
}

int StartUninstall(const std::wstring& cmd) {
    mc::SetNoDisk(true);
    // Run from a copy in %TEMP% so MacClone.exe itself can be deleted.
    const std::wstring self = mc::ExePath();
    const std::wstring dir = mc::DirOf(self);
    wchar_t tmp[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tmp);
    wchar_t name[64];
    swprintf(name, 64, L"MacClone-Uninstall-%lu.exe", GetTickCount());
    const std::wstring copy = std::wstring(tmp) + name;
    if (!CopyFileW(self.c_str(), copy.c_str(), FALSE)) {
        // Could not copy: uninstall from here; the exe itself is removed at the next sign-in.
        return RunUninstaller(cmd + L" --uninstall-run \"" + dir + L"\"");
    }
    std::wstring line = L"\"" + copy + L"\" --uninstall-run \"" + dir + L"\"";
    if (HasArg(cmd, L"--quiet")) line += L" --quiet";
    const std::wstring report = ArgAfter(cmd, L"--report");
    if (!report.empty()) line += L" --report \"" + report + L"\"";
    STARTUPINFOW si = {sizeof(si)};
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(copy.c_str(), &line[0], nullptr, nullptr, FALSE, 0, nullptr, tmp, &si, &pi)) {
        DeleteFileW(copy.c_str());
        return RunUninstaller(cmd + L" --uninstall-run \"" + dir + L"\"");
    }
    CloseHandle(pi.hThread);
    if (HasArg(cmd, L"--quiet")) {
        // Quiet uninstall (Apps & features, tests): wait so the caller sees the result.
        WaitForSingleObject(pi.hProcess, 120000);
        DWORD code = 1;
        GetExitCodeProcess(pi.hProcess, &code);
        CloseHandle(pi.hProcess);
        return static_cast<int>(code);
    }
    CloseHandle(pi.hProcess);
    return 0;
}

int RunUninstaller(const std::wstring& cmd) {
    mc::SetNoDisk(true);
    std::wstring dir = ArgAfter(cmd, L"--uninstall-run");
    // Only accept the folder MacClone was installed to (as recorded at install time), or the
    // default one: the uninstaller never deletes files anywhere else.
    const std::wstring recorded = ReadString(kAppKey, L"InstallDir");
    if (Lower(dir) != Lower(recorded) && Lower(dir) != Lower(DefaultInstallDir())) dir = recorded.empty() ? DefaultInstallDir() : recorded;
    Options o;
    int code;
    if (HasArg(cmd, L"--quiet")) {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        Progress pr;
        const bool ok = Uninstall(dir, o, pr);
        WriteReport(ArgAfter(cmd, L"--report"), ok, pr, true);
        code = ok ? 0 : 1;
    } else {
        code = RunWindow(true, dir, o, cmd);
    }
    // Delete this temporary copy once it has exited.
    const std::wstring self = mc::ExePath();
    wchar_t tmp[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tmp);
    if (Lower(self).compare(0, wcslen(tmp), Lower(tmp)) == 0) {
        wchar_t sys[MAX_PATH] = {};
        GetSystemDirectoryW(sys, MAX_PATH);
        const std::wstring cmdExe = std::wstring(sys) + L"\\cmd.exe";
        std::wstring line = L"\"" + cmdExe + L"\" /c ping -n 3 127.0.0.1 >nul & del /f /q \"" + self + L"\"";
        STARTUPINFOW si = {sizeof(si)};
        PROCESS_INFORMATION pi = {};
        if (CreateProcessW(cmdExe.c_str(), &line[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, tmp, &si, &pi)) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
    }
    return code;
}

} // namespace setup
