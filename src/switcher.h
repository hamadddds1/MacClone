// The app switcher: Alt+Tab shows the running apps as big icons in a row on a glass panel, like
// Cmd+Tab on the Mac. Tab (and the arrow keys) move along, Shift+Tab goes back, letting go of Alt
// brings the chosen app to the front, Esc cancels. A quick Alt+Tab tap switches to the last app
// without showing the panel at all.
//
// The keys are read by a low-level keyboard hook on a thread of its own, so a busy frame never
// slows typing. Nothing is loaded into other apps. In games, while MacClone isn't answering, or
// when the setting is off, Windows' own Alt+Tab works as always.
#pragma once
#include "imm.h"

#include <map>

namespace switcher {
// What the hook does with a key, given whether a switch is under way (updated in place).
enum class Action { Pass, Next, Back, Commit, Cancel, Swallow };
Action KeyAction(bool& active, DWORD vk, bool down, bool alt, bool shift, bool ctrl);
// What the hook does with a key for Quick Look (Space in File Explorer).
enum class QlAction { Pass, Toggle, Close, Nav, Swallow };
QlAction QuickLookKey(bool& spaceHeld, bool open, DWORD vk, bool down, bool mods, bool explorer);
// Starts or stops the switcher's keys; they go to `target` as the messages below. The hook runs
// while the switcher or Quick Look wants it.
bool Install(HWND target);
void Uninstall();
bool SetQuickLookTarget(HWND target);
void SetQuickLookOpen(bool open);
bool Installed();
// While a game is in front, Alt+Tab stays Windows' own.
void SetBlocked(bool blocked);
// While MacClone keeps itself out of screen captures (Live glass), the hook holds back Print
// Screen (with any modifiers) and Win+Shift+S and tells `target` (kMsgShotKey); once MacClone
// shows in captures, ReplayShotKey sends the key on to Windows. If MacClone doesn't answer within
// 0.4 s the key goes on anyway. nullptr stops.
bool SetShotTarget(HWND target);
void ReplayShotKey();
enum : UINT { kMsgNext = WM_APP + 0x3C0, kMsgCommit, kMsgCancel, kMsgQuickLook, kMsgQuickLookClose, kMsgQuickLookNav, kMsgShotKey };
} // namespace switcher

class AppSwitcher : public ImmSurface {
public:
    ~AppSwitcher() override;
    bool Create();
    bool Active() const { return active_; }

    struct Entry {
        HWND h = nullptr;
        std::wstring key, name;
    };
    // Self-test: a switch over these apps, then the moves the keys make.
    void StartForTest(const std::vector<Entry>& apps, bool back = false) { Begin(&apps, back); }
    void StepForTest(bool back) { Step(back); }
    int SelectedForTest() const { return sel_; }
    HWND CommitForTest() {
        HWND h = Choice();
        End(false);
        return h;
    }
    void ShowNowForTest() { Reveal(); }

protected:
    void DrawUI(ID2D1DeviceContext* dc) override;
    void OnClick(int id) override;
    void OnHover(int id) override;
    void DropCaches() override;
    LRESULT HandleMore(UINT m, WPARAM w, LPARAM l) override;

private:
    enum : int { kCell0 = 100 };
    struct App_ {
        Entry e;
        ComPtr<ID2D1Bitmap1> bmp;
        uint64_t gen = 0;
    };
    void Begin(const std::vector<Entry>* only, bool back);
    void Step(bool back);
    void Reveal();
    HWND Choice() const;
    void End(bool activate);
    const IconPixels& IconFor(const std::wstring& key);

    std::vector<App_> apps_;
    std::map<std::wstring, IconPixels> icons_; // icons of apps seen in a switch, kept small
    bool active_ = false, shown_ = false;
    int sel_ = 0;
    POINT revealAt_ = {};      // where the pointer was when the panel came up
    bool pointerMoved_ = false; // a panel under a still pointer doesn't pick by hover
    float icon_ = 88, cell_ = 112;
    glass::Cache cache_;
};
