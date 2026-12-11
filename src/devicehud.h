// The device card: when headphones (or any Bluetooth device) connect or disconnect, a small glass
// card slides in under the right end of the menu bar, like the Mac's AirPods card. The device's
// icon springs in inside a ring that pulses outward, a check (or a slash) pops onto it, and the
// battery level fills in. It leaves by itself after a few seconds (later while the pointer rests
// on it) and only draws frames while something on it moves.
#pragma once
#include "bt.h"
#include "imm.h"

class DeviceHud : public ImmSurface {
public:
    bool Create();
    void Present(const bt::Change& c);
    bool IsOpen() const { return Visible() && !Closing(); }
    int ShownCount() const { return shown_; }

protected:
    void DropCaches() override { cache_ = glass::Cache(); }
    void DrawUI(ID2D1DeviceContext* dc) override;
    void OnClick(int id) override;
    bool ExtraAnimating() override;
    LRESULT HandleMore(UINT m, WPARAM w, LPARAM l) override;

private:
    void Place();
    void Leave();
    bt::Change cur_;
    double since_ = 0;
    int shown_ = 0;
    glass::Cache cache_;
};
