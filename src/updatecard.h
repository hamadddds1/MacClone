// The update card: a glass card at the top right that says a new MacClone is out, shows what's new,
// and walks through the update with an animated four-step progress (download, check, install,
// restart). After the restart the new MacClone shows the same card once more to say it worked.
//
// It only draws frames while something moves (the progress, a spinner); a card that waits for the
// user's choice costs nothing.
#pragma once
#include "imm.h"
#include "updater.h"

class UpdateCard : public ImmSurface {
public:
    bool Create();
    // Shows the card (sliding in) for the updater's state.
    void Present();
    // The updater moved on (WM_MC_UPDATE); a card on screen follows it.
    void OnUpdater(const update::Status& s);
    // After an update: the new MacClone tells how it went.
    void ShowOutcome(const update::Outcome& o);
    void Close();
    bool IsOpen() const { return Visible() && !Closing(); }
    // Snapshots and the self-test: shows a made-up state without touching the updater.
    // 0 available, 1 downloading, 2 installing, 3 done, 4 failed, 5 checking.
    void ShowForTest(int what);

protected:
    void DropCaches() override { cache_ = glass::Cache(); }
    void DrawUI(ID2D1DeviceContext* dc) override;
    void OnClick(int id) override;
    bool OnKey(WPARAM vk) override;
    bool ExtraAnimating() override;
    void TickUI(double now, float dt) override;
    LRESULT HandleMore(UINT m, WPARAM w, LPARAM l) override;

private:
    enum class View { Hidden, Checking, UpToDate, Available, Progress, Failed, Done, DoneFailed };
    View CurrentView() const;
    float TargetHeight(View v) const;
    void Place();
    void Header(ID2D1DeviceContext* dc, const D2D1_RECT_F& r, View v);
    void Badge(ID2D1DeviceContext* dc, float cx, float cy, View v);
    void DrawProgress(ID2D1DeviceContext* dc, const D2D1_RECT_F& r);
    void DrawNotes(ID2D1DeviceContext* dc, const D2D1_RECT_F& r, float y, float h);
    float NotesHeight() const;
    void Leave();
    void ArmLeave(double seconds);
    void ResetSteps();

    update::Status st_;
    update::Outcome outcome_;
    bool outcomeShown_ = false;
    bool test_ = false;
    bool placed_ = false;
    int step_ = 0;            // the step shown: 0 download, 1 check, 2 install, 3 restart
    double stepSince_ = 0;
    bool installAsked_ = false;
    double viewSince_ = 0;
    View lastView_ = View::Hidden;
    RECT lastHit_ = {};
    glass::Cache cache_;
};
