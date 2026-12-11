// The dock: pinned and running apps, the Apps launcher, the Downloads folder and the Trash, on
// MacClone's own glass. Magnification, bounce, drag to reorder, drag out to remove, auto-hide.
#pragma once
#include "app.h"
#include "apps.h"
#include "dockbg.h"

#include <cmath>
#include <limits>
#include <mutex>

class Dock : public Surface, public GlassSource {
public:
    bool Create();
    // Monitor, size or settings changed.
    void Relayout();
    void RefreshRunning();
    void UpdateBackgroundTimer(); // starts or stops the animated background as conditions change
    // A window appeared, vanished or changed: refresh the running apps soon (debounced).
    void RequestRefresh();
    void ReloadIcons();
    // MacClone hides the dock while an app is in full screen.
    void SetSuppressed(bool s);
    void OnIconsLoaded();
    void OnFolderLoaded();
    void OnTimer(UINT_PTR id);
    void GlassRects(std::vector<RECT>& out) override;

    // Height of the space the dock keeps free at the bottom (pixels), 0 when hidden.
    int ReservedHeight() const;
    // Where an app's icon sits on screen (pixels). False if the app is not in the dock.
    bool IconScreenRect(const std::wstring& key, RECT& out);
    // Starts the bounce for an app that is opening.
    void BounceFor(const std::wstring& key);
    // Unread notices changed: re-count each app's red badge.
    void UpdateBadges();
    // A window came to the front: its app's notices count as read.
    void ForegroundSeen(HWND h);
    // The animated background (settings changed or the GIF finished loading).
    void ConfigureBackground();
    std::wstring BackgroundStatus() const { return bg_.Status(); }

protected:
    void Draw(ID2D1DeviceContext* dc) override;
    bool Animating() override { return animating_; }
    void Tick(double now, float dt) override;
    LRESULT Handle(UINT m, WPARAM w, LPARAM l) override;

public:
    // For --selftest: the point (client pixels) to click on the Apps icon (which = 0) or the first
    // pinned app (which = 1), and how many launches the dock has started.
    bool TestPoint(int which, POINT* pt, std::wstring* name);
    // Self-test: how many app tiles (pinned or running, plus Downloads and Trash) have their
    // own icon loaded, out of how many.
    std::pair<int, int> IconsLoadedForTest() const;
    int LaunchCount() const { return launches_; }
    // Self-test: the badge count on the app whose name matches (-1 when it is not in the dock),
    // and adds a running, unpinned app the way a window from outside the dock would.
    int BadgeForTest(const std::wstring& name) const;
    // The icon the dock shows for an app key (empty if the app isn't in the dock).
    IconPixels IconForKey(const std::wstring& key) const;
    bool AddRunningForTest(const std::wstring& exe, bool* bounced);
    std::vector<std::wstring> AppNamesForTest() const;

private:
    int launches_ = 0;
    enum class Kind { Apps, App, Separator, Downloads, Trash };

    struct Item {
        uint64_t id = 0;
        Kind kind = Kind::App;
        std::wstring entry, key, name, iconSource;
        bool pinned = false, running = false, removing = false, front = false;
        IconPixels icon;
        ComPtr<ID2D1Bitmap1> bmp;
        uint64_t bmpGen = 0;
        int iconPx = 0;
        int iconTries = 0; // failed icon loads so far; a retry follows later
        float vis = 1.0f, offset = 0.0f, dot = 0.0f;
        int badgeN = 0, badgeShown = 0; // unread notices; the number drawn while it fades out
        float badge = 0.0f;             // 0..1 pop-in of the badge
        double bounceStart = -1.0, bounceStopAt = 0.0;
        float prev = std::numeric_limits<float>::quiet_NaN();
        float slotL = 0, slotW = 0, cx = 0, size = 0, scale = 1, iconTop = 0, iconBottom = 0;
    };

    Item MakeApp(const std::wstring& entry, bool pinned);
    Item MakeSpecial(Kind k);
    void BuildItems();
    void RequestIcons(const std::vector<uint64_t>& ids);
    void RetryMissingIcons();
    void TrashStateChanged(bool full);
    bool DrawIconBitmap(ID2D1DeviceContext* dc, Item& it, const D2D1_RECT_F& r);
    void SavePinned();
    Item* Find(uint64_t id);
    int IndexOf(uint64_t id) const;
    int PinnedEnd() const;
    int RunningEnd() const;
    void BeginListChange();
    void EndListChange();
    void Pin(uint64_t id, int at);
    void Unpin(uint64_t id);
    std::vector<HWND> WindowsFor(const std::wstring& key) const;

    void OnClick(Item& it);
    void Launch(Item& it);
    void StartBounce(Item& it, int cycles);
    void StopBounceSoon(Item& it);
    void ShowItemMenu(Item& it);
    void ShowDockMenu();
    void ShowDownloads(Item& it);
    void OnDropFiles(HDROP drop);
    void EndDrag(bool cancel);
    POINT MenuPoint(const Item& it) const;

    void UpdateGeometry(bool force);
    void Layout(double now);
    float BounceOffset(const Item& it, double now) const;
    Item* HitTest(float x, float y);
    void UpdateRegion();
    void DrawItem(ID2D1DeviceContext* dc, Item& it, const D2D1_RECT_F& r, float alpha);
    void DrawLabel(ID2D1DeviceContext* dc);
    void DrawBadge(ID2D1DeviceContext* dc, const Item& it, const D2D1_RECT_F& r);
    void CheckAutoHide();

    std::vector<Item> items_;
    uint64_t nextId_ = 1;

    // Geometry (window pixels).
    RECT mon_ = {};
    float s_ = 40, g_ = 5, unit_ = 45, padH_ = 8, padTop_ = 6, padBottom_ = 6, barH_ = 52, radius_ = 18;
    float margin_ = 6, sepW_ = 14, M_ = 1.7f, range_ = 120;
    int iconPx_ = 96;
    float barBottomRest_ = 0;
    D2D1_RECT_F bar_ = {};

    // Input.
    bool hovering_ = false, tracking_ = false, lbDown_ = false, menuOpen_ = false;
    float mx_ = 0, my_ = 0;
    POINT downPt_ = {};
    uint64_t pressedId_ = 0;
    bool releasing_ = false; // inside our own ReleaseCapture (WM_CAPTURECHANGED is not a cancel then)
    bool dragging_ = false, dragRemove_ = false;
    uint64_t dragId_ = 0;
    float dragX_ = 0, dragY_ = 0, grabDX_ = 0, grabDY_ = 0;

    // Animation.
    float hov_ = 0, hideT_ = 0, hideTarget_ = 0;
    bool suppressed_ = false;
    uint64_t labelId_ = 0;
    float labelA_ = 0, labelTarget_ = 0;
    D2D1_RECT_F labelRect_ = {};
    bool animating_ = false, fixOffsets_ = false;
    bool listedOnce_ = false; // the first running list came in (apps open at start do not bounce)
    double lastHoverTime_ = 0;
    bool trashFull_ = false;
    glass::Cache cache_;
    dockbg::Background bg_;
    bool bgTimer_ = false;
    ULONG trashNotify_ = 0;
    bool BackgroundShouldRun() const;

    // Icons loaded on a worker thread.
    std::mutex iconMu_;
    std::vector<std::pair<uint64_t, IconPixels>> loaded_;
    std::vector<uint64_t> iconFailed_; // ids whose icon could not be loaded this time
    std::vector<StackItem> folder_;
    bool folderPending_ = false;
    uint64_t folderFor_ = 0;
};
