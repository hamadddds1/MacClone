#include "updatecard.h"
#include "app.h"
#include "apps.h"

#include <algorithm>
#include <cmath>

using namespace ui;
using update::Phase;

namespace {
const float kW = 360, kM = 26, kMaxH = 330;
const UINT_PTR kTimerLeave = 1;
const int kIdCard = 100, kIdClose = 101, kIdUpdate = 102, kIdLater = 103, kIdSkip = 104, kIdCancel = 105, kIdRetry = 106,
          kIdOk = 107, kIdNotes = 108;
const int kAnimH = 1, kAnimFill = 2, kAnimCheck = 3, kAnimStep = 4;
// How long each step stays on screen at least, so a fast download still reads as four steps.
const double kMinStep[4] = {0.6, 0.9, 1.1, 0.0};

D2D1_COLOR_F Green() { return Rgba(52, 199, 89); }
D2D1_COLOR_F Red() { return Rgba(255, 69, 58); }

std::wstring Mb(uint64_t bytes) {
    wchar_t b[32];
    swprintf(b, 32, L"%.1f MB", bytes / 1048576.0);
    return b;
}

int StepOf(Phase p) {
    switch (p) {
    case Phase::Downloading: return 0;
    case Phase::Verifying:
    case Phase::Ready: return 1;
    case Phase::Installing: return 2;
    default: return -1;
    }
}
} // namespace

bool UpdateCard::Create() {
    return CreateWindowFor(L"MacClone.Update", WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, WS_POPUP, nullptr,
                           L"MacClone Update");
}

void UpdateCard::Place() {
    scale_ = App::Get().MonitorScale();
    const RECT mon = App::Get().MonitorRect();
    const int w = static_cast<int>((kW + 2 * kM) * scale_);
    const int h = static_cast<int>((kMaxH + 2 * kM) * scale_);
    const int x = mon.right - w + static_cast<int>(10 * scale_);
    const int y = mon.top + App::Get().MenuBarHeight() + static_cast<int>(2 * scale_) - static_cast<int>(kM * scale_) + 8;
    SetBounds(x, y, w, h);
    UpdateScale();
    lastHit_ = RECT{};
}

UpdateCard::View UpdateCard::CurrentView() const {
    if (outcome_.found && outcomeShown_) return outcome_.ok ? View::Done : View::DoneFailed;
    switch (st_.phase) {
    case Phase::Checking: return View::Checking;
    case Phase::UpToDate: return View::UpToDate;
    case Phase::Available: return View::Available;
    case Phase::Downloading:
    case Phase::Verifying:
    case Phase::Ready:
    case Phase::Installing: return View::Progress;
    case Phase::Failed: return View::Failed;
    default: return View::Hidden;
    }
}

float UpdateCard::NotesHeight() const {
    const std::wstring& n = outcome_.found && outcomeShown_ ? outcome_.notes : st_.rel.notes;
    if (n.empty()) return 0;
    return std::min(118.0f, Measure(n, 12.0f, DWRITE_FONT_WEIGHT_NORMAL, kW - 32).height + 2);
}

float UpdateCard::TargetHeight(View v) const {
    switch (v) {
    case View::Checking: return 104;
    case View::UpToDate: return 76;
    case View::Available:
    case View::Done: {
        const float nh = NotesHeight();
        return 76 + (nh > 0 ? 20 + nh + 14 : 0) + 30 + 16;
    }
    case View::Progress: return 206;
    case View::Failed:
    case View::DoneFailed: {
        const std::wstring& e = v == View::DoneFailed ? outcome_.error : st_.error;
        const float eh = e.empty() ? 0 : std::min(80.0f, Measure(e, 12.0f, DWRITE_FONT_WEIGHT_NORMAL, kW - 32).height + 2);
        return 74 + eh + 14 + 30 + 16;
    }
    default: return 76;
    }
}

void UpdateCard::Present() {
    if (IsOpen()) {
        Repaint();
        return;
    }
    Place();
    const float h0 = TargetHeight(CurrentView());
    SetSpring(kAnimH, h0);
    Show(true, false);
    const bool reduce = App::Get().Cfg().reduceMotion;
    AnimateSlideIn(reduce ? 0.0f : (kW + kM) * scale_, 0.0f, reduce ? 0.2f : 0.45f, true);
    Repaint();
}

void UpdateCard::ResetSteps() {
    step_ = std::max(0, StepOf(st_.phase));
    stepSince_ = mc::Now();
    installAsked_ = false;
    SetSpring(kAnimStep, static_cast<float>(step_));
}

void UpdateCard::OnUpdater(const update::Status& s) {
    const bool wasProgress = StepOf(st_.phase) >= 0;
    st_ = s;
    if (outcomeShown_ && s.phase != Phase::Idle) {
        // A new check (Try Again) takes over from the "how it went" card.
        outcomeShown_ = false;
        outcome_ = update::Outcome{};
    }
    if (!wasProgress && StepOf(s.phase) >= 0) ResetSteps();
    if (s.phase == Phase::Available || s.phase == Phase::Failed) KillTimer(hwnd_, kTimerLeave);
    if (s.phase == Phase::UpToDate) ArmLeave(4.0);
    if (s.phase == Phase::Idle && IsOpen() && !outcomeShown_) Leave();
    Repaint();
}

void UpdateCard::ShowOutcome(const update::Outcome& o) {
    outcome_ = o;
    outcomeShown_ = true;
    st_ = update::Status{};
    SetSpring(kAnimCheck, 0);
    Present();
    if (o.ok) ArmLeave(10.0);
}

void UpdateCard::ShowForTest(int what) {
    test_ = true;
    outcome_ = update::Outcome{};
    outcomeShown_ = false;
    update::Status s;
    s.rel.version = L"0.0.0.6";
    s.rel.size = 5846528;
    s.rel.notes = L"• Updates itself: MacClone checks GitHub, downloads the new installer, checks it and restarts.\n"
                  L"• Releases carry only MacCloneSetup.exe.";
    switch (what) {
    case 0: s.phase = Phase::Available; break;
    case 1:
        s.phase = Phase::Downloading;
        s.done = 2202009;
        s.total = s.rel.size;
        s.bytesPerSec = 1.4 * 1048576;
        break;
    case 2: s.phase = Phase::Installing; break;
    case 3:
        outcome_.found = outcome_.ok = true;
        outcome_.version = L"0.0.0.6";
        outcome_.notes = s.rel.notes;
        outcomeShown_ = true;
        s = update::Status{};
        break;
    case 4:
        s.phase = Phase::Failed;
        s.error = L"The download didn't match its checksum, so it was thrown away. Try again.";
        break;
    default: s.phase = Phase::Checking; break;
    }
    st_ = s;
    ResetSteps();
    if (what == 2) {
        step_ = 2;
        SetSpring(kAnimStep, 2);
    }
    if (what == 1) SetSpring(kAnimFill, 0.375f);
    if (what == 3) SetSpring(kAnimCheck, 1);
    if (IsOpen()) Show(false);
    Place();
    SetSpring(kAnimH, TargetHeight(CurrentView()));
    Show(true, false);
    Repaint();
}

void UpdateCard::ArmLeave(double seconds) {
    if (hwnd_) SetTimer(hwnd_, kTimerLeave, static_cast<UINT>(seconds * 1000), nullptr);
}

void UpdateCard::Leave() {
    if (!IsOpen()) return;
    KillTimer(hwnd_, kTimerLeave);
    const bool reduce = App::Get().Cfg().reduceMotion;
    AnimateSlideOut(reduce ? 0.0f : (kW + kM) * scale_ * 0.6f, 0.0f, 0.26f);
}

void UpdateCard::Close() {
    if (!test_) update::Updater::Get().Dismiss();
    if (outcomeShown_) {
        outcomeShown_ = false;
        outcome_ = update::Outcome{};
    }
    Leave();
}

LRESULT UpdateCard::HandleMore(UINT m, WPARAM w, LPARAM l) {
    if (m == WM_TIMER && w == kTimerLeave) {
        KillTimer(hwnd_, kTimerLeave);
        // Stays while the pointer rests on it.
        if (MouseInside()) ArmLeave(2.0);
        else Close();
        return 0;
    }
    if (m == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    return Surface::Handle(m, w, l);
}

bool UpdateCard::ExtraAnimating() {
    if (!Visible()) return false;
    const View v = CurrentView();
    return v == View::Checking || v == View::Progress;
}

void UpdateCard::TickUI(double now, float) {
    if (CurrentView() != View::Progress) return;
    // The step shown follows the updater's, one step at a time, each staying long enough to read.
    const int real = StepOf(st_.phase);
    if (step_ < 3 && real > step_ && now - stepSince_ >= kMinStep[step_]) {
        ++step_;
        stepSince_ = now;
    }
    if (step_ == 2 && st_.phase == Phase::Installing && now - stepSince_ >= kMinStep[2]) {
        step_ = 3; // the installer closes MacClone and starts it again
        stepSince_ = now;
    }
    if (!test_ && st_.phase == Phase::Ready && step_ == 1 && !installAsked_ && now - stepSince_ >= kMinStep[1]) {
        installAsked_ = true;
        update::Updater::Get().Install();
    }
    if (!test_ && st_.phase == Phase::Installing && now - st_.changedAt > 90) {
        // The installer should have restarted MacClone long ago.
        st_.phase = Phase::Failed;
        st_.error = mc::T(L"Installer tidak selesai. MacClone masih versi " MACCLONE_VERSION L".",
                          L"The installer didn't finish. MacClone is still on " MACCLONE_VERSION L".");
        Repaint();
    }
}

void UpdateCard::OnClick(int id) {
    auto& u = update::Updater::Get();
    switch (id) {
    case kIdUpdate:
        if (!test_) u.Download();
        break;
    case kIdLater:
    case kIdClose:
    case kIdOk: Close(); break;
    case kIdSkip:
        App::Get().Cfg().updateSkip = st_.rel.version;
        App::Get().SaveConfig();
        Close();
        break;
    case kIdCancel:
        if (!test_) u.Cancel();
        break;
    case kIdRetry:
        if (test_) break;
        if (outcomeShown_ || st_.checkFailed) {
            outcomeShown_ = false;
            outcome_ = update::Outcome{};
            u.Check(true);
        } else {
            u.Download();
        }
        break;
    case kIdNotes:
        if (!st_.rel.page.empty()) apps::OpenAsync(st_.rel.page);
        break;
    }
}

bool UpdateCard::OnKey(WPARAM vk) {
    const View v = CurrentView();
    if (vk == VK_ESCAPE && v != View::Progress) {
        Close();
        return true;
    }
    if (vk == VK_RETURN) {
        if (v == View::Available) OnClick(kIdUpdate);
        else if (v == View::Failed || v == View::DoneFailed) OnClick(kIdRetry);
        else if (v != View::Progress) Close();
        return true;
    }
    return false;
}

void UpdateCard::Badge(ID2D1DeviceContext* dc, float cx, float cy, View v) {
    const auto& th = Th();
    const float now = static_cast<float>(FrameTime());
    D2D1_COLOR_F c = th.accent;
    if (v == View::UpToDate || v == View::Done) c = Green();
    if (v == View::Failed || v == View::DoneFailed) c = Red();
    if (v == View::Checking) c = th.dark ? Rgba(110, 110, 118) : Rgba(140, 140, 148);
    // A white ring keeps the badge apart from the icon under it.
    FillCircle(dc, cx, cy, 12.5f, th.dark ? Rgba(40, 40, 44) : Rgba(255, 255, 255));
    float grow = 1.0f;
    if (v == View::Done || v == View::UpToDate) grow = std::max(0.0f, Spring(kAnimCheck, 1.0f, 18.0f, 0.55f));
    FillCircle(dc, cx, cy, 10.5f * std::min(grow, 1.25f), c);
    const D2D1_COLOR_F w = Rgba(255, 255, 255);
    switch (v) {
    case View::Checking: ArcStroke(dc, cx, cy, 5.5f, -now * 360.0f, -now * 360.0f + 250.0f, w, 1.8f); break;
    case View::Done:
    case View::UpToDate: {
        // The check draws itself on.
        const float t = std::clamp(grow, 0.0f, 1.0f);
        const D2D1_POINT_2F a = D2D1::Point2F(cx - 4.5f, cy + 0.2f), b = D2D1::Point2F(cx - 1.4f, cy + 3.3f),
                            e = D2D1::Point2F(cx + 4.8f, cy - 3.6f);
        const float t1 = std::min(1.0f, t * 2.2f), t2 = std::clamp(t * 2.2f - 1.0f, 0.0f, 1.0f);
        Line(dc, a, D2D1::Point2F(a.x + (b.x - a.x) * t1, a.y + (b.y - a.y) * t1), w, 2.0f);
        if (t2 > 0) Line(dc, b, D2D1::Point2F(b.x + (e.x - b.x) * t2, b.y + (e.y - b.y) * t2), w, 2.0f);
        break;
    }
    case View::Failed:
    case View::DoneFailed: Text(dc, L"!", D2D1::RectF(cx - 8, cy - 9, cx + 8, cy + 8), 13.0f, w, kCenter, DWRITE_FONT_WEIGHT_BOLD); break;
    case View::Progress: {
        if (step_ == 0) {
            // The arrow dips as if dropping into place.
            const float dy = 1.2f * std::sin(now * 6.0f);
            GDownload(dc, D2D1::RectF(cx - 6, cy - 6 + dy, cx + 6, cy + 6 + dy), w);
        } else if (step_ == 1) {
            GShield(dc, D2D1::RectF(cx - 6, cy - 6, cx + 6, cy + 6), w);
        } else {
            ArcStroke(dc, cx, cy, 5.5f, -now * 300.0f, -now * 300.0f + 270.0f, w, 1.8f);
        }
        break;
    }
    default: GDownload(dc, D2D1::RectF(cx - 6, cy - 6, cx + 6, cy + 6), w); break;
    }
}

void UpdateCard::Header(ID2D1DeviceContext* dc, const D2D1_RECT_F& r, View v) {
    const auto& th = Th();
    const D2D1_RECT_F ic = D2D1::RectF(r.left + 16, r.top + 16, r.left + 60, r.top + 60);
    if (v == View::Progress) {
        // A soft glow breathes behind the icon while the update runs.
        const float p = 0.5f + 0.5f * std::sin(static_cast<float>(FrameTime()) * 3.0f);
        SoftGlow(dc, (ic.left + ic.right) / 2, (ic.top + ic.bottom) / 2, 34 + 4 * p, 34 + 4 * p, Alpha(th.accent, 0.18f + 0.10f * p));
    }
    IconMacClone(dc, ic);
    Badge(dc, ic.right - 3, ic.bottom - 3, v);
    std::wstring title, sub;
    const std::wstring ver = st_.rel.version;
    switch (v) {
    case View::Checking:
        title = mc::T(L"Mencari pembaruan…", L"Checking for updates…");
        sub = mc::T(L"Menanyakan versi terbaru ke GitHub", L"Asking GitHub for the newest version");
        break;
    case View::UpToDate:
        title = mc::T(L"MacClone sudah terbaru", L"You're up to date");
        sub = std::wstring(L"MacClone ") + MACCLONE_VERSION + mc::T(L" adalah versi terbaru.", L" is the newest version.");
        break;
    case View::Available:
        title = L"MacClone " + ver + mc::T(L" sudah tersedia", L" is available");
        sub = std::wstring(mc::T(L"Kamu memakai ", L"You have ")) + MACCLONE_VERSION + (st_.rel.size ? L" · " + Mb(st_.rel.size) : L"");
        break;
    case View::Progress:
        title = mc::T(L"Memperbarui MacClone", L"Updating MacClone");
        sub = std::wstring(MACCLONE_VERSION) + L"  →  " + ver;
        break;
    case View::Failed:
        title = st_.checkFailed ? mc::T(L"Tidak bisa mencari pembaruan", L"Couldn't check for updates")
                                : mc::T(L"Pembaruan gagal", L"The update didn't work");
        sub = st_.checkFailed ? mc::T(L"MacClone tetap jalan seperti biasa.", L"MacClone keeps running as it is.")
                              : std::wstring(mc::T(L"MacClone masih versi ", L"MacClone is still on ")) + MACCLONE_VERSION;
        break;
    case View::Done:
        title = mc::T(L"MacClone sudah diperbarui", L"MacClone is up to date");
        sub = std::wstring(mc::T(L"Sekarang versi ", L"Now on version ")) + MACCLONE_VERSION;
        break;
    case View::DoneFailed:
        title = mc::T(L"Pembaruan tidak terpasang", L"The update didn't install");
        sub = std::wstring(mc::T(L"MacClone masih versi ", L"MacClone is still on ")) + MACCLONE_VERSION;
        break;
    default: break;
    }
    Text(dc, title, D2D1::RectF(r.left + 72, r.top + 18, r.right - 16, r.top + 38), 14.0f, th.text, kLeft, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    Text(dc, sub, D2D1::RectF(r.left + 72, r.top + 39, r.right - 16, r.top + 57), 12.0f, th.text2);
}

void UpdateCard::DrawNotes(ID2D1DeviceContext* dc, const D2D1_RECT_F& r, float y, float h) {
    const auto& th = Th();
    const std::wstring& n = outcome_.found && outcomeShown_ ? outcome_.notes : st_.rel.notes;
    Text(dc, mc::T(L"YANG BARU", L"WHAT'S NEW"), D2D1::RectF(r.left + 16, y, r.right - 16, y + 16), 10.5f, th.text3, kLeft,
         DWRITE_FONT_WEIGHT_SEMI_BOLD);
    y += 20;
    const D2D1_RECT_F box = D2D1::RectF(r.left + 16, y, r.right - 16, y + h);
    dc->PushAxisAlignedClip(box, D2D1_ANTIALIAS_MODE_ALIASED);
    Text(dc, n, D2D1::RectF(box.left, box.top, box.right, box.top + 1000), 12.0f, th.text, kLeft, DWRITE_FONT_WEIGHT_NORMAL, true);
    dc->PopAxisAlignedClip();
}

void UpdateCard::DrawProgress(ID2D1DeviceContext* dc, const D2D1_RECT_F& r) {
    const auto& th = Th();
    const float now = static_cast<float>(FrameTime());
    // The four steps, joined by lines that fill as the update moves along.
    const wchar_t* labels[4] = {mc::T(L"Unduh", L"Download"), mc::T(L"Periksa", L"Check"), mc::T(L"Pasang", L"Install"),
                                mc::T(L"Mulai ulang", L"Restart")};
    const float y = r.top + 82, x0 = r.left + 44, x1 = r.right - 44, gap = (x1 - x0) / 3;
    const float s = Spring(kAnimStep, static_cast<float>(step_), 14.0f, 0.9f);
    const D2D1_COLOR_F idle = th.dark ? Rgba(255, 255, 255, 0.14f) : Rgba(0, 0, 0, 0.10f);
    for (int i = 0; i < 3; ++i) {
        const float a = x0 + gap * i + 11, b = x0 + gap * (i + 1) - 11;
        Line(dc, D2D1::Point2F(a, y), D2D1::Point2F(b, y), idle, 2.0f);
        const float f = std::clamp(s - i, 0.0f, 1.0f);
        if (f > 0.01f) Line(dc, D2D1::Point2F(a, y), D2D1::Point2F(a + (b - a) * f, y), th.accent, 2.0f);
    }
    for (int i = 0; i < 4; ++i) {
        const float cx = x0 + gap * i;
        const bool done = s >= i + 0.98f && i < step_, cur = i == step_;
        if (cur) {
            // The current step pulses gently.
            const float p = 0.5f + 0.5f * std::sin(now * 4.0f);
            FillCircle(dc, cx, y, 13 + 3 * p, Alpha(th.accent, 0.20f * (1 - p) + 0.08f));
        }
        FillCircle(dc, cx, y, 9.5f, done || cur ? th.accent : idle);
        if (done) GCheck(dc, D2D1::RectF(cx - 5.5f, y - 5.5f, cx + 5.5f, y + 5.5f), th.onAccent);
        else Text(dc, std::to_wstring(i + 1), D2D1::RectF(cx - 9, y - 9, cx + 9, y + 8), 10.5f, cur ? th.onAccent : th.text3, kCenter,
                  DWRITE_FONT_WEIGHT_SEMI_BOLD);
        Text(dc, labels[i], D2D1::RectF(cx - 40, y + 14, cx + 40, y + 30), 11.0f, cur ? th.text : th.text3, kCenter,
             cur ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL);
    }

    // The bar: the download fills it; checking keeps it full with a moving shine; installing and
    // restarting run a sliding segment, since only the installer knows how far it is.
    const D2D1_RECT_F bar = D2D1::RectF(r.left + 18, r.top + 130, r.right - 18, r.top + 137);
    FillRR(dc, bar, 3.5f, idle);
    const float bw = bar.right - bar.left;
    if (step_ == 0 && st_.total > 0) {
        const float target = std::clamp(static_cast<float>(static_cast<double>(st_.done) / st_.total), 0.0f, 1.0f);
        const float f = Spring(kAnimFill, target, 10.0f, 1.0f);
        const D2D1_RECT_F fill = D2D1::RectF(bar.left, bar.top, bar.left + std::max(7.0f, bw * f), bar.bottom);
        FillRR(dc, fill, 3.5f, th.accent);
        dc->PushAxisAlignedClip(fill, D2D1_ANTIALIAS_MODE_ALIASED);
        const float sx = bar.left + std::fmod(now * 160.0f, bw + 120.0f) - 60.0f;
        if (auto g = Gradient(dc, D2D1::Point2F(sx - 40, 0), D2D1::Point2F(sx + 40, 0), Rgba(255, 255, 255, 0.0f), Rgba(255, 255, 255, 0.45f)))
            dc->FillRectangle(D2D1::RectF(sx - 40, bar.top, sx, bar.bottom), g.Get());
        if (auto g = Gradient(dc, D2D1::Point2F(sx, 0), D2D1::Point2F(sx + 40, 0), Rgba(255, 255, 255, 0.45f), Rgba(255, 255, 255, 0.0f)))
            dc->FillRectangle(D2D1::RectF(sx, bar.top, sx + 40, bar.bottom), g.Get());
        dc->PopAxisAlignedClip();
    } else if (step_ == 1 || (step_ == 0 && st_.total == 0)) {
        const float f = Spring(kAnimFill, step_ == 1 ? 1.0f : 0.15f, 10.0f, 1.0f);
        const D2D1_RECT_F fill = D2D1::RectF(bar.left, bar.top, bar.left + std::max(7.0f, bw * f), bar.bottom);
        FillRR(dc, fill, 3.5f, step_ == 1 ? Green() : th.accent);
        dc->PushAxisAlignedClip(fill, D2D1_ANTIALIAS_MODE_ALIASED);
        const float sx = bar.left + std::fmod(now * 220.0f, bw + 120.0f) - 60.0f;
        if (auto g = Gradient(dc, D2D1::Point2F(sx - 50, 0), D2D1::Point2F(sx + 50, 0), Rgba(255, 255, 255, 0.0f), Rgba(255, 255, 255, 0.5f)))
            dc->FillRectangle(D2D1::RectF(sx - 50, bar.top, sx + 50, bar.bottom), g.Get());
        dc->PopAxisAlignedClip();
    } else {
        const float seg = bw * 0.28f;
        const float t = std::fmod(now * 0.9f, 1.0f);
        const float pos = bar.left - seg + (bw + seg) * mc::EaseInOut(t);
        const D2D1_RECT_F fill = D2D1::RectF(std::max(bar.left, pos), bar.top, std::min(bar.right, pos + seg), bar.bottom);
        if (fill.right > fill.left + 1) FillRR(dc, fill, 3.5f, th.accent);
    }

    // What is happening, and how far along.
    std::wstring left, right;
    switch (step_) {
    case 0:
        left = st_.total ? Mb(st_.done) + mc::T(L" dari ", L" of ") + Mb(st_.total) : mc::T(L"Mengunduh…", L"Downloading…");
        if (st_.bytesPerSec > 1024) {
            wchar_t b[64];
            const double secs = st_.total > st_.done ? (st_.total - st_.done) / st_.bytesPerSec : 0;
            if (secs >= 1) swprintf(b, 64, mc::T(L"%.1f MB/d · %.0f d lagi", L"%.1f MB/s · %.0f s left"), st_.bytesPerSec / 1048576.0, secs);
            else swprintf(b, 64, L"%.1f MB/s", st_.bytesPerSec / 1048576.0);
            right = b;
        }
        break;
    case 1:
        left = mc::T(L"Memeriksa unduhan (SHA-256)…", L"Checking the download (SHA-256)…");
        right = mc::T(L"Cocok", L"Matches");
        if (st_.phase == Phase::Verifying) right.clear();
        break;
    case 2: left = mc::T(L"Memasang ", L"Installing ") + st_.rel.version + L"…"; break;
    default: left = mc::T(L"Memulai ulang MacClone…", L"Restarting MacClone…"); break;
    }
    Text(dc, left, D2D1::RectF(bar.left, bar.bottom + 8, bar.right - 120, bar.bottom + 26), 11.5f, th.text2);
    if (!right.empty()) Text(dc, right, D2D1::RectF(bar.right - 160, bar.bottom + 8, bar.right, bar.bottom + 26), 11.5f, th.text3, kRight);

    const D2D1_RECT_F foot = D2D1::RectF(r.left + 16, r.bottom - 44, r.right - 16, r.bottom - 14);
    if (step_ == 0) {
        Button(dc, kIdCancel, D2D1::RectF(foot.right - 86, foot.top, foot.right, foot.bottom), mc::T(L"Batal", L"Cancel"));
    } else {
        Text(dc, mc::T(L"MacClone akan menutup dan membuka lagi sendiri.", L"MacClone closes and opens again by itself."),
             D2D1::RectF(foot.left, foot.top, foot.right, foot.bottom), 11.5f, th.text3);
    }
}

void UpdateCard::DrawUI(ID2D1DeviceContext* dc) {
    const auto& th = Th();
    const View v = CurrentView();
    if (v != lastView_) {
        lastView_ = v;
        viewSince_ = FrameTime();
    }
    if (v == View::Hidden) return;
    const float h = Spring(kAnimH, TargetHeight(v), 20.0f, 0.95f);
    const D2D1_RECT_F r = D2D1::RectF(kM, kM, kM + kW, kM + std::min(kMaxH, h));
    // Clicks reach only the card itself; the rest of the window lets them through.
    const RECT hit = RECT{static_cast<LONG>((kM - 8) * scale_), static_cast<LONG>((kM - 8) * scale_), static_cast<LONG>((kM + kW) * scale_),
                          static_cast<LONG>(r.bottom * scale_)};
    if (hit.bottom != lastHit_.bottom || hit.right != lastHit_.right) {
        lastHit_ = hit;
        SetHitRects({hit});
        const int e = static_cast<int>(8 * scale_), m = static_cast<int>(kM * scale_);
        UseGlassRegion({RECT{m - e, m - e, m + e, m + e}});
    }
    DrawGlass(dc, cache_, r, 16, true, 0.14f);
    HitArea(kIdCard, r);
    dc->PushAxisAlignedClip(r, D2D1_ANTIALIAS_MODE_ALIASED);
    Header(dc, r, v);
    const D2D1_RECT_F foot = D2D1::RectF(r.left + 16, r.bottom - 46, r.right - 16, r.bottom - 16);
    switch (v) {
    case View::Checking: {
        const D2D1_RECT_F bar = D2D1::RectF(r.left + 18, r.top + 78, r.right - 18, r.top + 84);
        FillRR(dc, bar, 3, th.dark ? Rgba(255, 255, 255, 0.14f) : Rgba(0, 0, 0, 0.10f));
        const float bw = bar.right - bar.left, seg = bw * 0.3f;
        const float pos = bar.left - seg + (bw + seg) * mc::EaseInOut(std::fmod(static_cast<float>(FrameTime()) * 0.8f, 1.0f));
        const D2D1_RECT_F fill = D2D1::RectF(std::max(bar.left, pos), bar.top, std::min(bar.right, pos + seg), bar.bottom);
        if (fill.right > fill.left + 1) FillRR(dc, fill, 3, th.accent);
        break;
    }
    case View::Available:
    case View::Done: {
        const float nh = NotesHeight();
        if (nh > 0) DrawNotes(dc, r, r.top + 76, nh);
        if (v == View::Available) {
            Button(dc, kIdUpdate, D2D1::RectF(foot.right - 118, foot.top, foot.right, foot.bottom), mc::T(L"Perbarui", L"Update Now"), true);
            Button(dc, kIdLater, D2D1::RectF(foot.right - 118 - 8 - 84, foot.top, foot.right - 126, foot.bottom), mc::T(L"Nanti", L"Later"));
            const std::wstring skip = mc::T(L"Lewati versi ini", L"Skip This Version");
            const D2D1_RECT_F sk = D2D1::RectF(foot.left, foot.top, foot.left + Measure(skip, 12.0f).width + 4, foot.bottom);
            const bool hov = HitArea(kIdSkip, sk);
            Text(dc, skip, sk, 12.0f, hov ? th.accent : th.text2);
        } else {
            Button(dc, kIdOk, D2D1::RectF(foot.right - 90, foot.top, foot.right, foot.bottom), L"OK", true);
            if (!outcome_.version.empty() && update::Compare(outcome_.version, MACCLONE_VERSION) != 0)
                Text(dc, L"(" + outcome_.version + L")", foot, 11.5f, th.text3);
        }
        break;
    }
    case View::Progress: DrawProgress(dc, r); break;
    case View::Failed:
    case View::DoneFailed: {
        const std::wstring& e = v == View::DoneFailed ? outcome_.error : st_.error;
        if (!e.empty()) {
            const D2D1_RECT_F er = D2D1::RectF(r.left + 16, r.top + 72, r.right - 16, r.top + 72 + 80);
            Text(dc, e, er, 12.0f, th.text, kLeft, DWRITE_FONT_WEIGHT_NORMAL, true);
        }
        Button(dc, kIdRetry, D2D1::RectF(foot.right - 110, foot.top, foot.right, foot.bottom), mc::T(L"Coba Lagi", L"Try Again"), true);
        Button(dc, kIdLater, D2D1::RectF(foot.right - 110 - 8 - 84, foot.top, foot.right - 118, foot.bottom), mc::T(L"Tutup", L"Close"));
        break;
    }
    default: break;
    }
    dc->PopAxisAlignedClip();
    // The close button at the corner, as on banners (not while the update runs).
    if (v != View::Progress && (MouseInside() || Hover(kIdClose))) {
        const D2D1_RECT_F c = D2D1::RectF(r.left - 7, r.top - 7, r.left + 13, r.top + 13);
        HitArea(kIdClose, c);
        FillCircle(dc, (c.left + c.right) / 2, (c.top + c.bottom) / 2, 10, th.dark ? Rgba(70, 70, 76) : Rgba(240, 240, 244));
        StrokeRR(dc, c, 10, th.separator);
        GClose(dc, Inset(c, 6, 6), th.text2);
    }
}
