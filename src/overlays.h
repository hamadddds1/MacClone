// Small windows the shell owns: notification banners, alerts, the intro, the performance overlay,
// and the invisible app bars that keep maximized windows clear of the dock and menu bar.
#pragma once
#include "app.h"

// Mac-style banners at the top right. Up to three stack; each leaves by itself after a few seconds.
// Each banner is its own small window: it is drawn once, and the compositor slides the finished
// picture in, along the stack and out again, on the GPU and in step with the screen's refresh.
class BannerCard : public ImmSurface {
public:
    struct Content {
        std::wstring title, body, app, aumid;
        IconPixels iconPx;
    };
    bool Create(Content c, int id);
    int Id() const { return id_; }
    bool Leaving() const { return leaving_; }
    // Moves the card to its place in the stack (slot 0 is the top), gliding from where it was.
    void PlaceAt(int slot, bool arriving);
    void Leave();
    double leaveAt = 0;
    std::function<void(BannerCard*)> onLeave;

protected:
    void DropCaches() override { cache_ = glass::Cache(); }
    void DrawUI(ID2D1DeviceContext* dc) override;
    void OnClick(int id) override;
    LRESULT HandleMore(UINT m, WPARAM w, LPARAM l) override;

private:
    Content c_;
    ComPtr<ID2D1Bitmap1> icon_;
    glass::Cache cache_;
    int id_ = 0, slot_ = -1;
    bool leaving_ = false;
};

class Banner {
public:
    bool Create() { return true; }
    // app/aumid/icon: for a notification from another app (clicking it opens that app).
    void Push(const std::wstring& title, const std::wstring& body, const std::wstring& app = L"",
              const std::wstring& aumid = L"", const IconPixels* icon = nullptr);
    bool Visible() const;
    void Show(bool show);
    // Screen rectangles of the banners on screen (tests).
    std::vector<RECT> CardRects() const;

private:
    void Restack();
    void Collect();
    std::vector<std::unique_ptr<BannerCard>> cards_;
    int nextId_ = 1;
};

// A centered alert with a title, text and up to three buttons.
class Alert : public ImmSurface {
public:
    bool Create(const std::wstring& title, const std::wstring& body, std::vector<std::wstring> buttons,
                std::function<void(int)> onDone, bool warning);
    bool Done() const { return done_ && !Visible(); }

protected:
    void DropCaches() override { cache_ = glass::Cache(); }
    void DrawUI(ID2D1DeviceContext* dc) override;
    void OnClick(int id) override;
    bool OnKey(WPARAM vk) override;
    void OnHidden() override;

private:
    void Finish(int button);
    std::wstring title_, body_;
    std::vector<std::wstring> buttons_;
    std::function<void(int)> onDone_;
    bool warning_ = false;
    bool done_ = false;
    int result_ = -1;
    float bodyH_ = 40;
    ComPtr<IDWriteTextLayout> bodyLayout_;
    glass::Cache cache_;
};

// The welcome screen shown on the first start (and from Settings > About).
class Intro : public ImmSurface {
public:
    bool Create();
    void Play();
    // Jumps to the tips page (tests).
    void NextStep() { step_ = 1; start_ = mc::Now(); Repaint(); }
    void Close();
    bool IsOpen() const { return Visible() && !Closing(); }

protected:
    void DropCaches() override { cache_ = glass::Cache(); }
    void DrawUI(ID2D1DeviceContext* dc) override;
    void OnClick(int id) override;
    bool OnKey(WPARAM vk) override;
    bool ExtraAnimating() override { return Visible(); }

private:
    double start_ = 0;
    int step_ = 0;
    glass::Cache cache_;
};

// Reserves a strip at the top or bottom of the primary monitor through the shell's app-bar list,
// so maximized windows stop at the menu bar and above the dock. The shell drops it by itself if
// MacClone ever goes away, so nothing is left behind.
class AppBarSlot {
public:
    ~AppBarSlot();
    bool Create(UINT edge); // ABE_TOP or ABE_BOTTOM
    void SetThickness(int px);
    // Stay registered even with no space reserved, to hear about full-screen apps.
    void Listen(bool on);
    void Remove();
    HWND Hwnd() const { return hwnd_; }

private:
    static LRESULT CALLBACK Proc(HWND h, UINT m, WPARAM w, LPARAM l);
    void Apply();
    HWND hwnd_ = nullptr;
    UINT edge_ = 0;
    int thickness_ = 0;
    bool registered_ = false;
    bool listen_ = false;
    bool reserving_ = false;
};

// Frame timing kept by the shell's loop, read by the overlay and the benchmark.
namespace perf {
struct Stats {
    double windowStart = 0;
    int frames = 0;            // frames presented (any window) in the window
    double worstMs = 0;        // slowest frame (CPU time for drawing all windows)
    double totalMs = 0;
    std::vector<std::pair<std::wstring, double>> perModule; // render ms in the window
    // Frame pacing: time between the starts of consecutive frames while animating.
    int intervals = 0;
    double intervalAvgMs = 0, intervalMaxMs = 0;
    int late = 0;              // frames that came more than half a refresh late (a visible hitch)
    double refreshHz = 0;
    uint64_t blurs = 0;        // times the glass blurred the screen in the window
};
void BeginFrame();
void RecordRender(const wchar_t* module, double ms);
void EndFrame(bool presented);
// The numbers of the last full second.
Stats Last();
// Process CPU (percent of one core) and memory (MB) since the previous call.
void ProcessUsage(double& cpuPercent, double& workingSetMb, double& privateMb);
// Every frame time (ms) while recording is on, for the benchmark.
void StartRecording();
std::vector<double> StopRecording();
} // namespace perf

// FPS, frame time, CPU and RAM at the top left. Off by default; costs nothing when off.
class PerfOverlay : public ImmSurface {
public:
    bool Create();
    void Start();
    void Stop();

protected:
    void DrawUI(ID2D1DeviceContext* dc) override;
    LRESULT HandleMore(UINT m, WPARAM w, LPARAM l) override;

private:
    perf::Stats stats_;
    double cpu_ = 0, ws_ = 0, priv_ = 0;
    void LogLine();
    HANDLE log_ = INVALID_HANDLE_VALUE;
    double lastLog_ = 0;
};
