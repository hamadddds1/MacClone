#include "dock.h"

#include "winanim.h"

#include <shellapi.h>
#include <shlobj.h>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <windowsx.h>

using namespace ui;

namespace {
const double kBouncePeriod = 0.62;
const float kPi = 3.14159265f;
const UINT_PTR kTimerRefresh = 1;
const float kBarShadow = 16.0f;   // the bar's shadow, in points
const float kLabelShadow = 8.0f;  // the name tag's shadow
const UINT_PTR kTimerHide = 2;
const UINT_PTR kTimerTrash = 3;
const UINT_PTR kTimerBg = 4;
const UINT_PTR kTimerIcons = 5;
// Waits before loading a missing icon again: right after logon the shell may not answer yet.
const UINT kIconRetryMs[] = {1500, 4000, 10000, 30000, 60000};
const UINT kMsgTrashChanged = WM_APP + 60;

} // namespace

bool Dock::Create() {
    if (!CreateWindowFor(L"MacClone.Dock", WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_ACCEPTFILES,
                         WS_POPUP, nullptr, L"MacClone Dock"))
        return false;
    DragAcceptFiles(hwnd_, TRUE);
    BuildItems();
    UpdateGeometry(true);
    RefreshRunning();
    // No polling: running apps refresh on window events (App calls RequestRefresh), and the Trash
    // icon refreshes when the shell reports a change in the Recycle Bin.
    trashFull_ = apps::RecycleBinHasItems();
    {
        PIDLIST_ABSOLUTE bin = nullptr;
        if (SUCCEEDED(SHGetSpecialFolderLocation(nullptr, CSIDL_BITBUCKET, &bin)) && bin) {
            SHChangeNotifyEntry e = {bin, TRUE};
            trashNotify_ = SHChangeNotifyRegister(hwnd_, SHCNRF_ShellLevel | SHCNRF_InterruptLevel | SHCNRF_NewDelivery,
                                                  SHCNE_DELETE | SHCNE_RMDIR | SHCNE_CREATE | SHCNE_MKDIR | SHCNE_UPDATEDIR |
                                                      SHCNE_UPDATEITEM | SHCNE_RENAMEITEM | SHCNE_RENAMEFOLDER,
                                                  kMsgTrashChanged, 1, &e);
            CoTaskMemFree(bin);
        }
    }
    Show(true);
    AnimateOpen(1.0f, w_ / 2.0f, static_cast<float>(h_), 0.45f, 40.0f * scale_);
    return true;
}

Dock::Item Dock::MakeApp(const std::wstring& entry, bool pinned) {
    Item it;
    it.id = nextId_++;
    it.kind = Kind::App;
    it.entry = entry;
    it.key = apps::KeyForEntry(entry);
    it.name = apps::NameForEntry(entry);
    it.iconSource = apps::IconSourceForEntry(entry);
    it.pinned = pinned;
    return it;
}

Dock::Item Dock::MakeSpecial(Kind k) {
    Item it;
    it.id = nextId_++;
    it.kind = k;
    it.pinned = true;
    if (k == Kind::Apps) it.name = L"Apps";
    // Downloads and Trash wear Windows' own folder and Recycle Bin icons; the drawn ones are
    // only shown until those load (or if they never do).
    if (k == Kind::Downloads) it.name = mc::T(L"Unduhan", L"Downloads"), it.iconSource = apps::DownloadsDir();
    if (k == Kind::Trash) it.name = mc::T(L"Sampah", L"Trash"), it.iconSource = apps::RecycleBinParsingName();
    return it;
}

void Dock::BuildItems() {
    // Keep running unpinned apps across a rebuild.
    std::vector<Item> running;
    for (auto& it : items_)
        if (it.kind == Kind::App && !it.pinned && !it.removing) running.push_back(std::move(it));
    items_.clear();
    const Config& c = App::Get().Cfg();
    if (c.showApps) items_.push_back(MakeSpecial(Kind::Apps));
    std::unordered_set<std::wstring> keys;
    for (const auto& e : c.pinned) {
        Item it = MakeApp(e, true);
        if (keys.insert(it.key).second) items_.push_back(std::move(it));
    }
    for (auto& it : running)
        if (keys.insert(it.key).second) items_.push_back(std::move(it));
    if (c.showDownloads || c.showTrash) {
        Item sep;
        sep.id = nextId_++;
        sep.kind = Kind::Separator;
        items_.push_back(sep);
    }
    if (c.showDownloads) items_.push_back(MakeSpecial(Kind::Downloads));
    if (c.showTrash) items_.push_back(MakeSpecial(Kind::Trash));
    std::vector<uint64_t> ids;
    for (auto& it : items_)
        if (!it.iconSource.empty() && it.icon.Empty()) ids.push_back(it.id);
    RequestIcons(ids);
}

void Dock::RequestIcons(const std::vector<uint64_t>& ids) {
    if (ids.empty()) return;
    std::vector<std::pair<uint64_t, std::wstring>> jobs;
    for (uint64_t id : ids)
        if (Item* it = Find(id)) jobs.emplace_back(id, it->iconSource);
    const int px = iconPx_;
    HWND notify = App::Get().Hwnd();
    std::thread([this, jobs, px, notify] {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        for (const auto& j : jobs) {
            IconPixels p;
            const bool ok = !j.second.empty() && apps::LoadIcon(j.second, px, p);
            std::lock_guard<std::mutex> lock(iconMu_);
            if (ok) loaded_.emplace_back(j.first, std::move(p));
            else iconFailed_.push_back(j.first);
        }
        CoUninitialize();
        PostMessageW(notify, WM_MC_ICONS, 0, 0);
    }).detach();
}

void Dock::OnIconsLoaded() {
    std::vector<std::pair<uint64_t, IconPixels>> got;
    std::vector<uint64_t> failed;
    {
        std::lock_guard<std::mutex> lock(iconMu_);
        got.swap(loaded_);
        failed.swap(iconFailed_);
    }
    for (auto& g : got)
        if (Item* it = Find(g.first)) {
            it->icon = std::move(g.second);
            it->bmp.Reset();
            it->iconPx = iconPx_;
            it->iconTries = 0;
        }
    // A missing icon is tried again later instead of leaving an empty tile for good.
    int fewest = -1;
    for (uint64_t id : failed)
        if (Item* it = Find(id)) {
            if (!it->icon.Empty()) continue; // a size change keeps the old picture meanwhile
            ++it->iconTries;
            if (fewest < 0 || it->iconTries < fewest) fewest = it->iconTries;
        }
    if (fewest > 0 && hwnd_) {
        const int n = static_cast<int>(std::size(kIconRetryMs));
        SetTimer(hwnd_, kTimerIcons, kIconRetryMs[std::min(fewest, n) - 1], nullptr);
    }
    dirty_ = true;
}

void Dock::RetryMissingIcons() {
    std::vector<uint64_t> ids;
    for (auto& it : items_)
        if (!it.iconSource.empty() && it.icon.Empty() && !it.removing) ids.push_back(it.id);
    RequestIcons(ids);
}

void Dock::ReloadIcons() {
    std::vector<uint64_t> ids;
    for (auto& it : items_)
        if (!it.iconSource.empty()) ids.push_back(it.id);
    RequestIcons(ids);
}

void Dock::TrashStateChanged(bool full) {
    if (full == trashFull_) return;
    trashFull_ = full;
    // The Recycle Bin's own icon shows whether it is full; load it again.
    for (auto& it : items_)
        if (it.kind == Kind::Trash) RequestIcons({it.id});
    dirty_ = true;
}

bool Dock::DrawIconBitmap(ID2D1DeviceContext* dc, Item& it, const D2D1_RECT_F& r) {
    if (it.icon.Empty()) return false;
    if (!it.bmp || it.bmpGen != Gfx::Get().Generation()) {
        it.bmp = Gfx::Get().MakeBitmap(it.icon);
        it.bmpGen = Gfx::Get().Generation();
    }
    if (!it.bmp) return false;
    dc->DrawBitmap(it.bmp.Get(), r, 1.0f, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
    return true;
}

int Dock::PinnedEnd() const {
    size_t i = 0;
    while (i < items_.size() && items_[i].kind == Kind::Apps) ++i;
    while (i < items_.size() && items_[i].kind == Kind::App && items_[i].pinned) ++i;
    return static_cast<int>(i);
}

int Dock::RunningEnd() const {
    for (size_t i = 0; i < items_.size(); ++i)
        if (items_[i].kind == Kind::Separator || items_[i].kind == Kind::Downloads || items_[i].kind == Kind::Trash)
            return static_cast<int>(i);
    return static_cast<int>(items_.size());
}

namespace {
bool NewAppHop() {
    const Config& c = App::Get().Cfg();
    return c.bounce && !c.reduceMotion;
}
} // namespace

void Dock::UpdateBadges() {
    const bool on = App::Get().Cfg().badges;
    bool changed = false;
    for (auto& it : items_) {
        if (it.kind != Kind::App) continue;
        const int n = on ? App::Get().UnreadFor(it.key, it.name) : 0;
        if (n == it.badgeN) continue;
        it.badgeN = n;
        if (n > 0) it.badgeShown = n;
        changed = true;
    }
    if (changed) {
        animating_ = true;
        dirty_ = true;
    }
}

void Dock::ForegroundSeen(HWND h) {
    if (!h || App::Get().Notices().empty()) return;
    const AppWindow w = apps::DescribeWindow(h);
    if (w.key.empty()) return;
    std::wstring name;
    for (const auto& it : items_)
        if (it.kind == Kind::App && it.key == w.key) name = it.name;
    App::Get().MarkRead(w.key, name);
}

int Dock::BadgeForTest(const std::wstring& name) const {
    for (const auto& it : items_)
        if (it.kind == Kind::App && !lstrcmpiW(it.name.c_str(), name.c_str())) return it.badgeN;
    return -1;
}

std::vector<std::wstring> Dock::AppNamesForTest() const {
    std::vector<std::wstring> out;
    for (const auto& it : items_)
        if (it.kind == Kind::App && !it.removing && !it.name.empty()) out.push_back(it.name);
    return out;
}

bool Dock::AddRunningForTest(const std::wstring& exe, bool* bounced) {
    // The same steps RefreshRunning takes for a window it has not seen before.
    Item it = MakeApp(exe, false);
    it.key = apps::KeyForEntry(exe);
    it.running = true;
    it.vis = 0.0f;
    if (listedOnce_ && NewAppHop()) StartBounce(it, 1);
    if (bounced) *bounced = it.bounceStart >= 0 && it.bounceStopAt - it.bounceStart < kBouncePeriod * 1.5;
    const uint64_t id = it.id;
    items_.insert(items_.begin() + RunningEnd(), std::move(it));
    UpdateBadges();
    const bool ok = Find(id) != nullptr;
    if (Item* p = Find(id)) p->removing = true, p->running = false; // slides back out
    UpdateGeometry(false);
    animating_ = true;
    dirty_ = true;
    return ok;
}

void Dock::RefreshRunning() {
    const auto wins = apps::EnumAppWindows();
    std::vector<const AppWindow*> order;
    std::unordered_map<std::wstring, const AppWindow*> first;
    for (const auto& w : wins)
        if (first.emplace(w.key, &w).second) order.push_back(&w);

    HWND fg = GetForegroundWindow();
    std::wstring fgKey;
    if (fg && !apps::IsOwnWindow(fg)) fgKey = apps::DescribeWindow(GetAncestor(fg, GA_ROOTOWNER)).key;

    bool changed = false;
    std::unordered_set<std::wstring> present;
    for (auto& it : items_) {
        if (it.kind != Kind::App) continue;
        present.insert(it.key);
        const bool running = first.count(it.key) > 0;
        it.front = !fgKey.empty() && it.key == fgKey;
        if (running != it.running) {
            it.running = running;
            changed = true;
            if (running && it.bounceStart >= 0) StopBounceSoon(it);
            // A pinned app opened from somewhere else (Start, a file, a link): one hop, the way
            // the Mac shows an app that just opened.
            else if (running && listedOnce_ && NewAppHop()) StartBounce(it, 1);
        }
        if (!it.pinned) {
            if (it.running && it.removing) {
                it.removing = false;
                changed = true;
            } else if (!it.running && !it.removing) {
                it.removing = true;
                changed = true;
            }
        }
    }
    int insertAt = RunningEnd();
    std::vector<uint64_t> fresh;
    for (const AppWindow* w : order) {
        if (present.count(w->key)) continue;
        const std::wstring entry = w->aumid.empty() ? w->exe : L"aumid:" + w->aumid;
        Item it = MakeApp(entry, false);
        it.key = w->key;
        it.running = true;
        it.vis = 0.0f;
        if (listedOnce_ && NewAppHop()) StartBounce(it, 1);
        fresh.push_back(it.id);
        items_.insert(items_.begin() + insertAt, std::move(it));
        ++insertAt;
        present.insert(w->key);
        changed = true;
    }
    RequestIcons(fresh);
    listedOnce_ = true;
    if (!fresh.empty()) UpdateBadges();
    if (changed) {
        UpdateGeometry(false);
        animating_ = true;
        dirty_ = true;
    }
}

void Dock::SavePinned() {
    Config& c = App::Get().Cfg();
    c.pinned.clear();
    for (const auto& it : items_)
        if (it.kind == Kind::App && it.pinned && !it.removing) c.pinned.push_back(it.entry);
    App::Get().SaveConfig();
}

Dock::Item* Dock::Find(uint64_t id) {
    for (auto& it : items_)
        if (it.id == id) return &it;
    return nullptr;
}

int Dock::IndexOf(uint64_t id) const {
    for (size_t i = 0; i < items_.size(); ++i)
        if (items_[i].id == id) return static_cast<int>(i);
    return -1;
}

void Dock::BeginListChange() {
    for (auto& it : items_) it.prev = it.cx + it.offset;
}

void Dock::EndListChange() {
    fixOffsets_ = true;
    animating_ = true;
    dirty_ = true;
}

void Dock::Pin(uint64_t id, int at) {
    int idx = IndexOf(id);
    if (idx < 0) return;
    BeginListChange();
    Item moved = std::move(items_[idx]);
    items_.erase(items_.begin() + idx);
    moved.pinned = true;
    moved.removing = false;
    const int lo = App::Get().Cfg().showApps ? 1 : 0;
    at = std::max(lo, std::min(at, PinnedEnd()));
    items_.insert(items_.begin() + at, std::move(moved));
    EndListChange();
    SavePinned();
}

void Dock::Unpin(uint64_t id) {
    int idx = IndexOf(id);
    if (idx < 0) return;
    BeginListChange();
    Item moved = std::move(items_[idx]);
    items_.erase(items_.begin() + idx);
    moved.pinned = false;
    if (!moved.running) moved.removing = true;
    const int at = moved.running ? PinnedEnd() : std::min(idx, RunningEnd());
    items_.insert(items_.begin() + at, std::move(moved));
    EndListChange();
    SavePinned();
}

std::vector<HWND> Dock::WindowsFor(const std::wstring& key) const {
    std::vector<HWND> out;
    for (const auto& w : apps::EnumAppWindows())
        if (w.key == key) out.push_back(w.hwnd);
    return out;
}

// ---------------------------------------------------------------------------------------------
// Actions

void Dock::StartBounce(Item& it, int cycles) {
    const double now = mc::Now();
    if (it.bounceStart < 0) it.bounceStart = now;
    it.bounceStopAt = std::max(it.bounceStopAt,
                               it.bounceStart + std::ceil((now - it.bounceStart) / kBouncePeriod + cycles) * kBouncePeriod);
    animating_ = true;
}

void Dock::StopBounceSoon(Item& it) {
    if (it.bounceStart < 0) return;
    const double t = mc::Now() - it.bounceStart;
    const double cycles = std::max(1.0, std::ceil(t / kBouncePeriod));
    it.bounceStopAt = std::min(it.bounceStopAt, it.bounceStart + cycles * kBouncePeriod);
}

void Dock::BounceFor(const std::wstring& key) {
    for (auto& it : items_)
        if (it.key == key && App::Get().Cfg().bounce && !it.running) StartBounce(it, 12);
}

bool Dock::TestPoint(int which, POINT* pt, std::wstring* name) {
    for (const auto& it : items_) {
        if (it.removing || it.vis < 0.5f) continue;
        if ((which == 0 && it.kind == Kind::Apps) || (which == 1 && it.kind == Kind::App && it.pinned)) {
            pt->x = static_cast<LONG>(it.slotL + it.offset + it.slotW / 2);
            pt->y = static_cast<LONG>((std::max(it.iconTop, bar_.top) + bar_.bottom) / 2);
            if (name) *name = it.name.empty() ? it.entry : it.name;
            return true;
        }
    }
    return false;
}

std::pair<int, int> Dock::IconsLoadedForTest() const {
    int have = 0, total = 0;
    for (const auto& it : items_) {
        if (it.removing || it.iconSource.empty()) continue;
        ++total;
        if (!it.icon.Empty()) ++have;
    }
    return {have, total};
}

void Dock::Launch(Item& it) {
    ++launches_;
    if (App::Get().Cfg().bounce && !it.running && !App::Get().Cfg().reduceMotion) {
        it.bounceStart = -1;
        it.bounceStopAt = 0;
        StartBounce(it, 12); // stops early once a window appears
    }
    apps::LaunchAsync(it.entry);
    dirty_ = true;
}

void Dock::OnClick(Item& it) {
    switch (it.kind) {
    case Kind::Apps:
        App::Get().ToggleLauncher(true);
        return;
    case Kind::Trash:
        apps::OpenRecycleBin();
        return;
    case Kind::Downloads:
        ShowDownloads(it);
        return;
    case Kind::Separator:
        return;
    case Kind::App:
        break;
    }
    const auto wins = WindowsFor(it.key);
    if (wins.empty()) {
        Launch(it);
        return;
    }
    HWND fg = GetForegroundWindow();
    HWND fgRoot = fg ? GetAncestor(fg, GA_ROOTOWNER) : nullptr;
    const bool front = std::find(wins.begin(), wins.end(), fg) != wins.end() ||
                       std::find(wins.begin(), wins.end(), fgRoot) != wins.end();
    if (front && App::Get().Cfg().clickToMinimize) {
        for (HWND w : wins)
            if (!IsIconic(w)) ShowWindowAsync(w, SW_MINIMIZE);
        return;
    }
    HWND top = wins.front();
    if (IsIconic(top)) {
        RECT r;
        if (App::Get().Anim() && IconScreenRect(it.key, r) && App::Get().Anim()->RestoreFromDock(top, r)) return;
    }
    apps::Activate(top);
}

POINT Dock::MenuPoint(const Item& it) const {
    return POINT{x_ + static_cast<LONG>(it.cx + it.offset), y_ + static_cast<LONG>(std::min(bar_.top, it.iconTop) - 10 * scale_)};
}

void Dock::ShowItemMenu(Item& item) {
    std::vector<MenuItem> m;
    const uint64_t id = item.id;
    if (item.kind == Kind::Trash) {
        m.push_back(MenuItem::Act(mc::T(L"Buka", L"Open"), [] { apps::OpenRecycleBin(); }));
        MenuItem empty = MenuItem::Act(mc::T(L"Kosongkan Sampah", L"Empty Trash"), [] {
            App::Get().ShowAlert(mc::T(L"Kosongkan Sampah?", L"Empty the Trash?"),
                                 mc::T(L"Semua file di Sampah akan dihapus permanen. Ini tidak bisa dibatalkan.",
                                       L"Everything in the Trash will be deleted for good. This can't be undone."),
                                 {mc::T(L"Kosongkan", L"Empty"), mc::T(L"Batal", L"Cancel")}, [](int b) {
                                     if (b == 0) {
                                         apps::EmptyRecycleBin(nullptr);
                                     }
                                 },
                                 true);
        });
        empty.disabled = !trashFull_;
        m.push_back(empty);
    } else if (item.kind == Kind::Apps) {
        m.push_back(MenuItem::Act(mc::T(L"Buka Apps", L"Open Apps"), [] { App::Get().ToggleLauncher(true); }));
        m.push_back(MenuItem::Act(mc::T(L"Cari…", L"Search…"), [] { App::Get().ToggleLauncher(false); }));
    } else if (item.kind == Kind::Downloads) {
        m.push_back(MenuItem::Act(mc::T(L"Buka di Explorer", L"Open in Explorer"),
                                  [] { apps::OpenAsync(apps::DownloadsDir()); }));
    } else if (item.kind == Kind::App) {
        const auto wins = WindowsFor(item.key);
        if (!wins.empty()) {
            m.push_back(MenuItem::Header(mc::T(L"Jendela", L"Windows")));
            HWND fg = GetForegroundWindow();
            for (HWND w : wins) {
                wchar_t title[256] = {};
                GetWindowTextW(w, title, 256);
                MenuItem wi = MenuItem::Act(title, [w] { apps::Activate(w); });
                wi.checked = w == fg;
                m.push_back(wi);
                if (m.size() > 12) break;
            }
            m.push_back(MenuItem::Sep());
        }
        MenuItem keep = MenuItem::Act(mc::T(L"Simpan di Dock", L"Keep in Dock"), [this, id] {
            if (Item* it = Find(id)) {
                if (it->pinned) Unpin(id);
                else Pin(id, PinnedEnd());
            }
        });
        keep.checked = item.pinned;
        m.push_back(keep);
        if (!item.entry.empty() && !mc::StartsWithI(item.entry, L"aumid:")) {
            const std::wstring path = item.entry;
            m.push_back(MenuItem::Act(mc::T(L"Tampilkan di Explorer", L"Show in Explorer"),
                                      [path] { apps::ShowInFolder(path); }));
        }
        const std::wstring entry = item.entry;
        m.push_back(MenuItem::Act(wins.empty() ? mc::T(L"Buka", L"Open") : mc::T(L"Jendela Baru", L"New Window"),
                                  [this, id] {
                                      if (Item* it = Find(id)) Launch(*it);
                                  }));
        if (!wins.empty()) {
            m.push_back(MenuItem::Sep());
            std::vector<HWND> ws = wins;
            m.push_back(MenuItem::Act(mc::T(L"Keluar", L"Quit"), [ws] {
                for (HWND w : ws) PostMessageW(w, WM_CLOSE, 0, 0);
            }));
        }
    }
    if (m.empty()) return;
    menuOpen_ = true;
    App::Get().Menu().onClosed = [this] {
        menuOpen_ = false;
        animating_ = true;
        dirty_ = true;
    };
    App::Get().Menu().Open(std::move(m), MenuPoint(item), true);
}

void Dock::ShowDockMenu() {
    Config& c = App::Get().Cfg();
    std::vector<MenuItem> m;
    MenuItem mag = MenuItem::Act(mc::T(L"Pembesaran", L"Magnification"), [] {
        App::Get().Cfg().magnify = !App::Get().Cfg().magnify;
        App::Get().SaveConfig();
        App::Get().ApplyConfig();
    });
    mag.checked = c.magnify;
    m.push_back(mag);
    MenuItem hide = MenuItem::Act(mc::T(L"Sembunyikan Otomatis", L"Automatically Hide"), [] {
        App::Get().Cfg().autoHide = !App::Get().Cfg().autoHide;
        App::Get().SaveConfig();
        App::Get().ApplyConfig();
    });
    hide.checked = c.autoHide;
    m.push_back(hide);
    m.push_back(MenuItem::Sep());
    m.push_back(MenuItem::Act(mc::T(L"Pengaturan Dock…", L"Dock Settings…"), [] { App::Get().OpenSettings(2); }));
    menuOpen_ = true;
    App::Get().Menu().onClosed = [this] {
        menuOpen_ = false;
        animating_ = true;
        dirty_ = true;
    };
    POINT p;
    GetCursorPos(&p);
    App::Get().Menu().Open(std::move(m), p, true);
}

void Dock::ShowDownloads(Item& it) {
    folderFor_ = it.id;
    if (folderPending_) return;
    folderPending_ = true;
    HWND notify = App::Get().Hwnd();
    std::thread([this, notify] {
        auto list = apps::ListFolder(apps::DownloadsDir(), 14);
        {
            std::lock_guard<std::mutex> lock(iconMu_);
            folder_ = std::move(list);
        }
        PostMessageW(notify, WM_MC_STACK, 0, 0);
    }).detach();
    StartBounce(it, 1);
}

void Dock::OnFolderLoaded() {
    folderPending_ = false;
    std::vector<StackItem> list;
    {
        std::lock_guard<std::mutex> lock(iconMu_);
        list = folder_;
    }
    Item* it = Find(folderFor_);
    if (!it) return;
    std::vector<MenuItem> m;
    m.push_back(MenuItem::Header(mc::T(L"Unduhan", L"Downloads")));
    if (list.empty()) {
        MenuItem e = MenuItem::Act(mc::T(L"Folder kosong", L"Folder is empty"), nullptr);
        e.disabled = true;
        m.push_back(e);
    }
    for (const auto& f : list) {
        const std::wstring path = f.path;
        m.push_back(MenuItem::Act((f.folder ? L"\U0001F4C1  " : L"") + f.name, [path] { apps::OpenAsync(path); }));
    }
    m.push_back(MenuItem::Sep());
    m.push_back(MenuItem::Act(mc::T(L"Buka di Explorer", L"Open in Explorer"), [] { apps::OpenAsync(apps::DownloadsDir()); }));
    menuOpen_ = true;
    App::Get().Menu().onClosed = [this] {
        menuOpen_ = false;
        animating_ = true;
        dirty_ = true;
    };
    App::Get().Menu().Open(std::move(m), MenuPoint(*it), true, 260);
}

void Dock::OnDropFiles(HDROP drop) {
    const UINT n = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
    POINT pt;
    DragQueryPoint(drop, &pt);
    // Drop position decides where the new apps go.
    int at = PinnedEnd();
    for (size_t i = 0; i < items_.size(); ++i)
        if (items_[i].kind == Kind::App && items_[i].pinned && pt.x < items_[i].cx) {
            at = static_cast<int>(i);
            break;
        }
    // Dropping files on the Trash moves them to the Recycle Bin.
    Item* onTrash = nullptr;
    for (auto& it : items_)
        if (it.kind == Kind::Trash && pt.x >= it.slotL && pt.x < it.slotL + it.slotW) onTrash = &it;
    std::vector<std::wstring> files;
    for (UINT i = 0; i < n; ++i) {
        wchar_t buf[MAX_PATH * 2] = {};
        DragQueryFileW(drop, i, buf, static_cast<UINT>(std::size(buf)));
        files.push_back(buf);
    }
    DragFinish(drop);
    if (onTrash) {
        std::wstring list;
        for (const auto& f : files) list += f + L'\0';
        list += L'\0';
        SHFILEOPSTRUCTW op = {};
        op.wFunc = FO_DELETE;
        op.pFrom = list.c_str();
        op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT;
        SHFileOperationW(&op);
        TrashStateChanged(apps::RecycleBinHasItems());
        return;
    }
    std::vector<uint64_t> fresh;
    for (const auto& f : files) {
        if (!mc::EndsWithI(f, L".exe") && !mc::EndsWithI(f, L".lnk")) continue;
        const std::wstring key = apps::KeyForEntry(f);
        bool exists = false;
        for (auto& it : items_)
            if (it.kind == Kind::App && it.key == key) {
                exists = true;
                if (!it.pinned) Pin(it.id, at);
            }
        if (exists) continue;
        BeginListChange();
        Item it = MakeApp(f, true);
        it.vis = 0;
        fresh.push_back(it.id);
        items_.insert(items_.begin() + std::min(at, static_cast<int>(items_.size())), std::move(it));
        ++at;
        EndListChange();
    }
    RequestIcons(fresh);
    SavePinned();
    UpdateGeometry(false);
}

void Dock::EndDrag(bool cancel) {
    if (!dragging_) return;
    Item* it = Find(dragId_);
    if (it && dragRemove_ && !cancel) {
        // Dropped above the dock: remove it (running apps stay until they close).
        it->offset = 0;
        Unpin(dragId_);
    } else if (it) {
        it->prev = dragX_ - grabDX_;
        it->offset = 0;
        fixOffsets_ = true;
        SavePinned();
    }
    dragging_ = false;
    dragRemove_ = false;
    dragId_ = 0;
    animating_ = true;
    dirty_ = true;
}

// ---------------------------------------------------------------------------------------------
// Geometry

void Dock::UpdateGeometry(bool force) {
    const Config& c = App::Get().Cfg();
    mon_ = App::Get().MonitorRect();
    const float scale = App::Get().MonitorScale();
    M_ = c.magnify ? std::max(1.0f, c.maxIconSize / static_cast<float>(c.iconSize)) : 1.0f;
    const float s = std::round(c.iconSize * scale);
    const bool sizeChanged = s != s_;
    s_ = s;
    g_ = std::round(s_ * 0.14f);
    unit_ = s_ + g_;
    padH_ = std::round(s_ * 0.18f);
    padTop_ = std::round(s_ * 0.15f);
    padBottom_ = std::round(s_ * 0.17f);
    barH_ = s_ + padTop_ + padBottom_;
    radius_ = std::round(barH_ * 0.36f);
    margin_ = std::round(6 * scale);
    sepW_ = std::round(s_ * 0.34f);
    range_ = unit_ * 2.8f;
    const int newIconPx = std::min(256, std::max(16, static_cast<int>(std::ceil(s_ * M_))));
    if (newIconPx > iconPx_ || newIconPx < iconPx_ / 2 || sizeChanged) {
        iconPx_ = newIconPx;
        if (!items_.empty()) ReloadIcons();
    }
    const int head = static_cast<int>(std::ceil(std::max(s_ * (M_ - 1.0f), s_ * 0.9f) + 48 * scale));
    const int H = static_cast<int>(std::ceil(margin_ + barH_ + head));
    const int W = mon_.right - mon_.left;
    if (force || W != w_ || H != h_ || x_ != mon_.left || y_ != mon_.bottom - H) {
        SetBounds(mon_.left, mon_.bottom - H, W, H);
        UpdateScale();
        ClearHitRects();
    }
    barBottomRest_ = h_ - margin_;
    animating_ = true;
    dirty_ = true;
}

void Dock::Relayout() {
    BuildItems();
    UpdateGeometry(true);
    RefreshRunning();
    ConfigureBackground();
}

void Dock::ConfigureBackground() {
    const RECT m = App::Get().MonitorRect();
    bg_.Configure(App::Get().Cfg(), hwnd_, m.right - m.left, static_cast<int>(barH_ + 4));
    dirty_ = true;
    UpdateBackgroundTimer();
}

bool Dock::BackgroundShouldRun() const {
    const Config& c = App::Get().Cfg();
    if (!bg_.Enabled() || suppressed_ || !visible_ || c.reduceMotion || App::Get().GameMode() || App::Get().Locked())
        return false;
    if (hideT_ > 0.98f && hideTarget_ >= 1) return false; // auto-hidden
    if (c.dockBgPauseOnBattery) {
        SYSTEM_POWER_STATUS ps = {};
        if (GetSystemPowerStatus(&ps) && (ps.SystemStatusFlag & 1)) return false; // battery saver
    }
    return true;
}

void Dock::UpdateBackgroundTimer() {
    const bool run = BackgroundShouldRun();
    if (run) {
        SetTimer(hwnd_, kTimerBg, static_cast<UINT>(std::max(15.0, bg_.FrameInterval() * 1000.0)), nullptr);
        bgTimer_ = true;
    } else if (bgTimer_) {
        KillTimer(hwnd_, kTimerBg);
        bgTimer_ = false;
        dirty_ = true;
    }
}

int Dock::ReservedHeight() const {
    const Config& c = App::Get().Cfg();
    if (suppressed_ || c.autoHide || !c.reserveSpace) return 0;
    return static_cast<int>(margin_ + barH_ + margin_ * 0.5f);
}

void Dock::SetSuppressed(bool s) {
    if (s == suppressed_) return;
    suppressed_ = s;
    if (s) {
        Show(false);
    } else {
        Show(true);
        animating_ = true;
    }
    UpdateBackgroundTimer();
    App::Get().GlassChanged();
}

bool Dock::IconScreenRect(const std::wstring& key, RECT& out) {
    for (auto& it : items_)
        if (it.kind == Kind::App && it.key == key && !it.removing) {
            const float l = it.cx + it.offset - s_ / 2;
            const float b = barBottomRest_ - padBottom_ + hideT_ * (barH_ + margin_ + 2);
            out = RECT{x_ + static_cast<LONG>(l), y_ + static_cast<LONG>(b - s_), x_ + static_cast<LONG>(l + s_),
                       y_ + static_cast<LONG>(b)};
            return true;
        }
    return false;
}

void Dock::GlassRects(std::vector<RECT>& out) {
    if (!Visible() || suppressed_ || hideT_ >= 0.999f) return;
    // Everything the bar can cover while it magnifies.
    out.push_back(RECT{x_, y_ + static_cast<LONG>(bar_.top) - 2, x_ + w_, y_ + h_});
}

float Dock::BounceOffset(const Item& it, double now) const {
    if (it.bounceStart < 0) return 0.0f;
    const double t = now - it.bounceStart;
    const double phase = std::fmod(t, kBouncePeriod) / kBouncePeriod;
    // A quick rise and a softer landing.
    const double y = phase < 0.45 ? std::sin(phase / 0.45 * kPi / 2) : std::cos((phase - 0.45) / 0.55 * kPi / 2);
    return static_cast<float>(y * y) * s_ * 0.55f;
}

void Dock::Layout(double now) {
    const size_t n = items_.size();
    std::vector<float> w0(n), sc(n, 1.0f);
    float W0 = 0;
    for (size_t i = 0; i < n; ++i) {
        w0[i] = (items_[i].kind == Kind::Separator ? sepW_ : unit_) * items_[i].vis;
        W0 += w0[i];
    }
    const float start = std::round(w_ * 0.5f - W0 * 0.5f);
    const bool magnifying = hov_ > 0.001f && M_ > 1.001f && W0 > 0;
    if (magnifying) {
        float cum = 0;
        for (size_t i = 0; i < n; ++i) {
            const float c0 = start + cum + w0[i] * 0.5f;
            cum += w0[i];
            if (items_[i].kind == Kind::Separator) continue;
            const float d = std::fabs(mx_ - c0);
            if (d < range_) {
                const float curve = 0.5f * (1.0f + std::cos(kPi * d / range_));
                sc[i] = 1.0f + (M_ - 1.0f) * hov_ * curve;
            }
        }
    }
    float left = start;
    if (magnifying) {
        const float a = std::min(std::max(mx_, start), start + W0);
        float cum0 = 0, cumM = 0;
        size_t j = n - 1;
        float f = 1.0f;
        for (size_t i = 0; i < n; ++i) {
            if (a <= start + cum0 + w0[i] || i == n - 1) {
                j = i;
                f = w0[i] > 0 ? (a - (start + cum0)) / w0[i] : 0.0f;
                break;
            }
            cum0 += w0[i];
            cumM += w0[i] * sc[i];
        }
        f = std::min(std::max(f, 0.0f), 1.0f);
        left = a - f * w0[j] * sc[j] - cumM;
    }
    const float hideOffset = hideT_ * (barH_ + margin_ + 2.0f);
    const float barBottom = barBottomRest_ + hideOffset;
    float x = left;
    for (size_t i = 0; i < n; ++i) {
        Item& it = items_[i];
        it.scale = sc[i];
        it.slotL = x;
        it.slotW = w0[i] * sc[i];
        it.cx = x + it.slotW * 0.5f;
        x += it.slotW;
        it.size = it.kind == Kind::Separator ? 0.0f : s_ * sc[i] * it.vis;
        it.iconBottom = barBottom - padBottom_ - BounceOffset(it, now);
        it.iconTop = it.iconBottom - it.size;
    }
    bar_ = D2D1::RectF(std::floor(left - padH_), barBottom - barH_, std::ceil(x + padH_), barBottom);
    if (fixOffsets_) {
        for (auto& it : items_) {
            if (!std::isnan(it.prev)) it.offset = it.prev - it.cx;
            it.prev = std::numeric_limits<float>::quiet_NaN();
        }
        fixOffsets_ = false;
    }
}

Dock::Item* Dock::HitTest(float x, float y) {
    for (auto& it : items_) {
        if (it.kind == Kind::Separator || it.removing || it.vis < 0.5f) continue;
        const float l = it.slotL + it.offset, r = l + it.slotW;
        if (x >= l && x < r && y >= std::min(it.iconTop, bar_.top) - 2 && y <= bar_.bottom) return &it;
    }
    return nullptr;
}

void Dock::UpdateRegion() {
    // Windows clips what the dock draws to this region, so it follows the rounded bar and reaches
    // as far as the bar's shadow (a rectangle here would show the shadow in square corners).
    std::vector<HitShape> shapes;
    auto clampRect = [&](float l, float t, float r, float b, RECT& rc) {
        rc = {static_cast<LONG>(std::floor(l)), static_cast<LONG>(std::floor(t)), static_cast<LONG>(std::ceil(r)),
              static_cast<LONG>(std::ceil(b))};
        rc.left = std::max<LONG>(rc.left, 0);
        rc.top = std::max<LONG>(rc.top, 0);
        rc.right = std::min<LONG>(rc.right, w_);
        rc.bottom = std::min<LONG>(rc.bottom, h_);
        return rc.right > rc.left && rc.bottom > rc.top;
    };
    auto add = [&](float l, float t, float r, float b, float radius, float shadow) {
        RECT rc;
        if (clampRect(l, t, r, b, rc)) shapes.push_back(HitShape{rc, radius, shadow});
    };
    if (hideT_ >= 0.999f) {
        // Hidden: a thin strip at the screen edge brings it back.
        add(bar_.left, static_cast<float>(h_) - std::max(2.0f, 2 * scale_), bar_.right, static_cast<float>(h_), 0, 0);
    } else {
        add(bar_.left, bar_.top, bar_.right, std::min(bar_.bottom, static_cast<float>(h_)), radius_, kBarShadow * scale_);
        float l = 1e9f, t = 1e9f, r = -1e9f;
        for (const auto& it : items_) {
            if (it.kind == Kind::Separator || it.iconTop >= bar_.top) continue;
            l = std::min(l, it.slotL + it.offset);
            r = std::max(r, it.slotL + it.offset + it.slotW);
            t = std::min(t, it.iconTop);
        }
        if (r > l) add(l - 1, t - 1, r + 1, bar_.top + 1, 0, 0);
        if (dragging_) add(dragX_ - grabDX_ - s_, dragY_ - grabDY_ - s_, dragX_ - grabDX_ + s_ * 2, dragY_ - grabDY_ + s_ * 2, 0, 0);
        // The app's name above its icon, with its own small shadow.
        if (labelA_ > 0.01f && labelRect_.right > labelRect_.left)
            add(labelRect_.left, labelRect_.top, labelRect_.right, labelRect_.bottom, 7 * scale_, kLabelShadow * scale_);
    }
    SetHitShapes(shapes); // does nothing when the shape didn't change
}

// ---------------------------------------------------------------------------------------------
// Frame

void Dock::Tick(double now, float dt) {
    const Config& c = App::Get().Cfg();
    bool moving = false;
    auto settle = [&](float& v, float target, float rate) {
        v = mc::Approach(v, target, rate, dt);
        if (v != target) moving = true;
    };
    settle(hov_, (hovering_ || dragging_) && !menuOpen_ ? 1.0f : 0.0f, c.reduceMotion ? 40.0f : 14.0f);
    // Label for the icon under the pointer.
    labelTarget_ = 0;
    if (hovering_ && !dragging_ && !menuOpen_ && hov_ > 0.2f) {
        if (Item* it = HitTest(mx_, my_)) {
            labelId_ = it->id;
            labelTarget_ = 1;
        }
    }
    settle(labelA_, labelTarget_, 24.0f);
    settle(hideT_, c.autoHide ? hideTarget_ : 0.0f, 10.0f);
    bool removed = false;
    for (auto& it : items_) {
        settle(it.vis, it.removing ? 0.0f : 1.0f, 12.0f);
        settle(it.dot, it.running ? 1.0f : 0.0f, 12.0f);
        settle(it.badge, it.badgeN > 0 ? 1.0f : 0.0f, c.reduceMotion ? 40.0f : 9.0f);
        if (it.offset != 0.0f) {
            it.offset *= std::exp(-15.0f * dt);
            if (std::fabs(it.offset) < 0.3f) it.offset = 0.0f;
            else moving = true;
        }
        if (it.bounceStart >= 0) {
            if (now >= it.bounceStopAt) it.bounceStart = -1;
            else moving = true;
        }
        if (it.removing && it.vis <= 0.0f) removed = true;
    }
    if (removed) {
        items_.erase(std::remove_if(items_.begin(), items_.end(), [](const Item& it) { return it.removing && it.vis <= 0.0f; }),
                     items_.end());
    }
    // Drag: reorder pinned apps as the pointer passes them.
    if (dragging_) {
        moving = true;
        const int idx = IndexOf(dragId_);
        const int lo = c.showApps ? 1 : 0, hi = PinnedEnd() - 1;
        if (idx >= lo && idx <= hi) {
            int target = idx;
            for (int i = lo; i <= hi; ++i) {
                if (i == idx) continue;
                const float cx = items_[i].cx + items_[i].offset;
                if (i < idx && dragX_ < cx) {
                    target = i;
                    break;
                }
                if (i > idx && dragX_ > cx) target = i;
            }
            if (target != idx) {
                BeginListChange();
                Item moved = std::move(items_[idx]);
                items_.erase(items_.begin() + idx);
                items_.insert(items_.begin() + target, std::move(moved));
                EndListChange();
            }
        }
        dragRemove_ = (dragY_ < bar_.top - s_ * 1.4f);
    }
    Layout(now);
    if (fixOffsets_) Layout(now);
    UpdateRegion();
    animating_ = moving;
    if (moving) App::Get().GlassChanged();
}

void Dock::DrawItem(ID2D1DeviceContext* dc, Item& it, const D2D1_RECT_F& r, float alpha) {
    if (alpha <= 0.01f) return;
    const bool layer = alpha < 0.99f;
    // The layer only covers the icon (plus its shadow), so fading costs only that much.
    if (layer) dc->PushLayer(D2D1::LayerParameters1(Inset(r, -(r.right - r.left) * 0.25f, -(r.bottom - r.top) * 0.25f), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                                   D2D1::IdentityMatrix(), alpha),
                             nullptr);
    switch (it.kind) {
    case Kind::Apps:
        IconApps(dc, r);
        break;
    case Kind::Downloads:
        if (!DrawIconBitmap(dc, it, r)) IconDownloads(dc, r);
        break;
    case Kind::Trash:
        if (!DrawIconBitmap(dc, it, r)) IconTrash(dc, r, trashFull_);
        break;
    case Kind::App:
        // Until Windows hands over the app's icon (or if it never does), a generic app icon
        // stands in, so no tile is ever empty.
        if (!DrawIconBitmap(dc, it, r)) IconGenericApp(dc, r);
        break;
    case Kind::Separator:
        break;
    }
    if (layer) dc->PopLayer();
}

void Dock::DrawLabel(ID2D1DeviceContext* dc) {
    if (labelA_ <= 0.01f) return;
    Item* it = Find(labelId_);
    if (!it || it->name.empty()) return;
    const bool dark = App::Get().Dark();
    const float px = 13.0f * scale_;
    const D2D1_SIZE_F sz = Measure(it->name, px, DWRITE_FONT_WEIGHT_NORMAL);
    const float w = std::min(sz.width + 22 * scale_, 420 * scale_), h = 26 * scale_;
    const float cx = it->cx + it->offset;
    const float bottom = std::min(it->iconTop, bar_.top) - 10 * scale_ + (1 - labelA_) * 4 * scale_;
    labelRect_ = D2D1::RectF(std::round(cx - w / 2), std::round(bottom - h), std::round(cx + w / 2), std::round(bottom));
    dc->PushLayer(D2D1::LayerParameters1(Inset(labelRect_, -16 * scale_, -16 * scale_), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                         D2D1::IdentityMatrix(), labelA_),
                  nullptr);
    glass::Glass::DrawShadow(dc, labelRect_, 7 * scale_, kLabelShadow * scale_, 0.25f);
    FillRR(dc, labelRect_, 7 * scale_, dark ? Rgba(40, 40, 46, 0.94f) : Rgba(250, 250, 252, 0.96f));
    glass::Glass::DrawRim(dc, labelRect_, 7 * scale_, dark, 0.8f);
    Text(dc, it->name, Inset(labelRect_, 10 * scale_, 0), px, dark ? Rgba(255, 255, 255, 0.95f) : Rgba(0, 0, 0, 0.85f), kCenter);
    dc->PopLayer();
}

void Dock::DrawBadge(ID2D1DeviceContext* dc, const Item& it, const D2D1_RECT_F& r) {
    // The Mac's red badge at the icon's top right: a circle for one digit, a pill for more. It
    // pops in with a small overshoot and shrinks away when the app is opened.
    const int n = it.badgeN > 0 ? it.badgeN : it.badgeShown;
    if (n <= 0) return;
    const std::wstring txt = n > 99 ? L"99+" : std::to_wstring(n);
    const float size = r.right - r.left;
    const float h = std::max(14.0f, std::round(size * 0.36f));
    const float px = h * 0.64f;
    const float tw = Measure(txt, px, DWRITE_FONT_WEIGHT_SEMI_BOLD).width;
    const float w = std::max(h, tw + h * 0.62f);
    const float t = mc::Clamp(it.badge, 0, 1);
    const float pop = t * (1.0f + 0.22f * std::sin(3.14159f * t)); // overshoot on the way in
    const float cx = r.right - h * 0.30f, cy = r.top + h * 0.30f;
    const D2D1_RECT_F b = D2D1::RectF(cx - w / 2, cy - h / 2, cx + w / 2, cy + h / 2);
    D2D1_MATRIX_3X2_F old;
    dc->GetTransform(&old);
    dc->SetTransform(D2D1::Matrix3x2F::Scale(pop, pop, D2D1::Point2F(cx, cy)) * old);
    const float a = it.vis * std::min(1.0f, t * 1.6f);
    FillRR(dc, Inset(b, -0.6f, -0.6f), h / 2 + 0.6f, Rgba(0, 0, 0, 0.18f * a)); // a soft edge on light icons
    FillRR(dc, b, h / 2, Rgba(255, 59, 48, a));
    Text(dc, txt, b, px, Rgba(255, 255, 255, a), kCenter, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    dc->SetTransform(old);
}

void Dock::Draw(ID2D1DeviceContext* dc) {
    if (suppressed_) return;
    const bool dark = App::Get().Dark();
    const double now = Gfx::Get().FrameNow();
    (void)now;
    // The glass bar.
    glass::Style st = AppGlassStyle();
    st.radius = radius_;
    st.blur *= scale_;
    st.shadowSize = kBarShadow * scale_;
    st.shadowAlpha = 0.22f;
    st.tint = mc::Clamp(st.tint - 0.05f, 0, 1);
    glass::Glass::Get().Draw(dc, cache_, bar_, POINT{x_, y_}, st);
    if (bg_.Enabled()) {
        bg_.Draw(dc, bar_, radius_, scale_, Gfx::Get().FrameNow(), dark);
        glass::Glass::DrawRim(dc, bar_, radius_, dark, 0.9f);
    }

    for (auto& it : items_) {
        if (it.kind == Kind::Separator) {
            if (it.vis < 0.01f) continue;
            const float x = std::round(it.cx + it.offset);
            const float h = barH_ * 0.56f;
            const float cy = (bar_.top + bar_.bottom) / 2;
            dc->FillRectangle(D2D1::RectF(x - 0.5f * scale_, cy - h / 2, x + 0.5f * scale_, cy + h / 2),
                              Gfx::Get().Brush(dark ? Rgba(255, 255, 255, 0.24f) : Rgba(0, 0, 0, 0.18f)));
            continue;
        }
        if (dragging_ && it.id == dragId_) continue;
        const float cx = it.cx + it.offset;
        const D2D1_RECT_F r = D2D1::RectF(cx - it.size / 2, it.iconTop, cx + it.size / 2, it.iconBottom);
        DrawItem(dc, it, r, it.vis);
        if (it.badge > 0.01f) DrawBadge(dc, it, r);
        // Running dot.
        if (it.dot > 0.01f) {
            const float d = std::max(3.0f, std::round(3.6f * scale_));
            const float y = bar_.bottom - padBottom_ * 0.42f;
            dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, y), d / 2, d / 2),
                            Gfx::Get().Brush(dark ? Rgba(255, 255, 255, 0.85f * it.dot) : Rgba(0, 0, 0, 0.7f * it.dot)));
        }
    }
    // The icon being dragged follows the pointer.
    if (dragging_) {
        if (Item* it = Find(dragId_)) {
            const float x = dragX_ - grabDX_, y = dragY_ - grabDY_;
            const D2D1_RECT_F r = D2D1::RectF(x, y, x + s_ * 1.06f, y + s_ * 1.06f);
            DrawItem(dc, *it, r, dragRemove_ ? 0.55f : 1.0f);
            if (dragRemove_) {
                const float t = s_ * 0.36f;
                FillCircle(dc, r.right - t * 0.3f, r.top + t * 0.3f, t / 2, Rgba(60, 60, 66, 0.92f));
                GClose(dc, D2D1::RectF(r.right - t * 0.3f - t * 0.32f, r.top + t * 0.3f - t * 0.32f, r.right - t * 0.3f + t * 0.32f,
                                       r.top + t * 0.3f + t * 0.32f),
                       Rgba(255, 255, 255));
            }
        }
    }
    DrawLabel(dc);
}

void Dock::CheckAutoHide() {
    const Config& c = App::Get().Cfg();
    if (!c.autoHide) {
        hideTarget_ = 0;
        return;
    }
    if (hovering_ || dragging_ || menuOpen_) {
        hideTarget_ = 0;
        lastHoverTime_ = mc::Now();
    } else if (mc::Now() - lastHoverTime_ > 0.5) {
        hideTarget_ = 1;
    }
    animating_ = true;
    dirty_ = true;
    UpdateBackgroundTimer();
}

void Dock::RequestRefresh() {
    // Window events come in bursts; refresh once when they settle.
    if (hwnd_) SetTimer(hwnd_, kTimerRefresh, 120, nullptr);
}

void Dock::OnTimer(UINT_PTR id) {
    if (id == kTimerRefresh) {
        KillTimer(hwnd_, kTimerRefresh);
        RefreshRunning();
    } else if (id == kTimerBg) {
        dirty_ = true;
        UpdateBackgroundTimer();
    } else if (id == kTimerHide) {
        CheckAutoHide();
        if (hideTarget_ >= 1 || !App::Get().Cfg().autoHide) KillTimer(hwnd_, kTimerHide);
    } else if (id == kTimerTrash) {
        KillTimer(hwnd_, kTimerTrash);
        TrashStateChanged(apps::RecycleBinHasItems());
    } else if (id == kTimerIcons) {
        KillTimer(hwnd_, kTimerIcons);
        RetryMissingIcons();
    }
}

LRESULT Dock::Handle(UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_NCHITTEST: {
        // The bar's shadow belongs to the window (so it isn't cut off) but takes no clicks.
        POINT p = {GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        ScreenToClient(hwnd_, &p);
        if (!InSolid(p.x, p.y)) return HTTRANSPARENT;
        break;
    }
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case kMsgTrashChanged: {
        // Shell change notification for the Recycle Bin; free the event, then check once things settle.
        PIDLIST_ABSOLUTE* pidls = nullptr;
        LONG ev = 0;
        HANDLE lock = SHChangeNotification_Lock(reinterpret_cast<HANDLE>(w), static_cast<DWORD>(l), &pidls, &ev);
        if (lock) SHChangeNotification_Unlock(lock);
        SetTimer(hwnd_, kTimerTrash, 400, nullptr);
        return 0;
    }
    case WM_DESTROY:
        if (trashNotify_) SHChangeNotifyDeregister(trashNotify_);
        trashNotify_ = 0;
        break;
    case WM_MC_DOCKBG:
        bg_.OnLoaded();
        dirty_ = true;
        UpdateBackgroundTimer();
        return 0;
    case WM_TIMER:
        if (w == kTimerRefresh || w == kTimerHide || w == kTimerTrash || w == kTimerBg) {
            OnTimer(w);
            return 0;
        }
        break;
    case WM_MOUSEMOVE: {
        mx_ = static_cast<float>(GET_X_LPARAM(l));
        my_ = static_cast<float>(GET_Y_LPARAM(l));
        if (!tracking_) {
            TRACKMOUSEEVENT tme = {sizeof(tme), TME_LEAVE, hwnd_, 0};
            TrackMouseEvent(&tme);
            tracking_ = true;
        }
        if (!hovering_) {
            hovering_ = true;
            hideTarget_ = 0;
            lastHoverTime_ = mc::Now();
        }
        if (lbDown_ && !dragging_ && pressedId_) {
            const POINT p = {static_cast<LONG>(mx_), static_cast<LONG>(my_)};
            if (std::abs(p.x - downPt_.x) > 6 * scale_ || std::abs(p.y - downPt_.y) > 6 * scale_) {
                Item* it = Find(pressedId_);
                if (it && it->kind == Kind::App && it->pinned) {
                    dragging_ = true;
                    dragId_ = it->id;
                    const float cx = it->cx + it->offset;
                    grabDX_ = downPt_.x - (cx - it->size / 2);
                    grabDY_ = downPt_.y - it->iconTop;
                    grabDX_ = grabDX_ * s_ / std::max(1.0f, it->size);
                    grabDY_ = grabDY_ * s_ / std::max(1.0f, it->size);
                }
            }
        }
        if (dragging_) {
            dragX_ = mx_;
            dragY_ = my_;
        }
        animating_ = true;
        dirty_ = true;
        return 0;
    }
    case WM_MOUSELEAVE:
        tracking_ = false;
        if (!dragging_) {
            hovering_ = false;
            lastHoverTime_ = mc::Now();
            if (App::Get().Cfg().autoHide) SetTimer(hwnd_, kTimerHide, 120, nullptr);
        }
        animating_ = true;
        dirty_ = true;
        return 0;
    case WM_LBUTTONDOWN: {
        mx_ = static_cast<float>(GET_X_LPARAM(l));
        my_ = static_cast<float>(GET_Y_LPARAM(l));
        lbDown_ = true;
        downPt_ = POINT{static_cast<LONG>(mx_), static_cast<LONG>(my_)};
        Item* it = HitTest(mx_, my_);
        pressedId_ = it ? it->id : 0;
        SetCapture(hwnd_);
        dirty_ = true;
        return 0;
    }
    case WM_LBUTTONUP: {
        mx_ = static_cast<float>(GET_X_LPARAM(l));
        my_ = static_cast<float>(GET_Y_LPARAM(l));
        const bool wasDown = lbDown_;
        const bool wasDragging = dragging_;
        const auto pressed = pressedId_;
        lbDown_ = false;
        // ReleaseCapture sends WM_CAPTURECHANGED right away; it must not cancel this click or drag.
        releasing_ = true;
        if (GetCapture() == hwnd_) ReleaseCapture();
        releasing_ = false;
        if (wasDragging) {
            EndDrag(false);
        } else if (wasDown && pressed) {
            Item* it = HitTest(mx_, my_);
            if (it && it->id == pressed) OnClick(*it);
        }
        pressedId_ = 0;
        dirty_ = true;
        return 0;
    }
    case WM_CAPTURECHANGED:
        if (!releasing_ && reinterpret_cast<HWND>(l) != hwnd_) {
            if (dragging_) EndDrag(true);
            lbDown_ = false;
            pressedId_ = 0;
        }
        break;
    case WM_RBUTTONUP: {
        mx_ = static_cast<float>(GET_X_LPARAM(l));
        my_ = static_cast<float>(GET_Y_LPARAM(l));
        if (Item* it = HitTest(mx_, my_)) ShowItemMenu(*it);
        else ShowDockMenu();
        return 0;
    }
    case WM_DROPFILES:
        OnDropFiles(reinterpret_cast<HDROP>(w));
        return 0;
    }
    return Surface::Handle(m, w, l);
}

IconPixels Dock::IconForKey(const std::wstring& key) const {
    for (const auto& it : items_)
        if (!key.empty() && it.key == key && !it.icon.Empty()) return it.icon;
    return IconPixels();
}
