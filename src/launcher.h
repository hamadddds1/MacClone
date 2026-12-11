// The launcher: a search box (Alt+Space) for apps, files, the web and quick math, and a full-screen
// grid of every installed app (the Apps icon in the dock).
//
// The window and the app list are made ahead of time, so opening it never waits for anything.
#pragma once
#include "app.h"
#include "spotlight.h"
#include "apps.h"

#include <mutex>
#include <unordered_map>

class Launcher : public ImmSurface {
public:
    bool Create();
    // Starts indexing the installed apps in the background (call once at startup and when apps
    // may have changed).
    void Reindex();
    void OnIndexReady();
    void Open(bool grid);
    void Close();
    bool IsOpen() const { return Visible() && !Closing(); }
    bool Grid() const { return grid_; }

protected:
    void DropCaches() override {
        cache_ = glass::Cache();
        for (auto& b : iconBmp_) b.Reset();
        fileBmp_.clear();
    }
    void DrawUI(ID2D1DeviceContext* dc) override;
    void OnClick(int id) override;
    void OnHover(int id) override;
    bool OnKey(WPARAM vk) override;
    void OnChar(wchar_t c) override;
    void OnWheel(float notches) override;
    void OnDeactivated() override { Close(); }
    LRESULT HandleMore(UINT m, WPARAM w, LPARAM l) override;

private:
    enum class Kind { App, Calc, Convert, File, Place, Files, Web };
    struct Result {
        Kind kind = Kind::App;
        int app = -1;           // index into apps_, or files_ for a file
        std::wstring target;    // a place's target
        int glyph = 0;
        std::wstring title, sub;
        int score = 0;
    };
    void Layout();
    void Search(bool keepSelection = false);
    void StartFileSearch(const std::wstring& q);
    void Activate(int index);
    void DrawSearch(ID2D1DeviceContext* dc);
    void DrawFileIcon(ID2D1DeviceContext* dc, int i, const D2D1_RECT_F& r, D2D1_COLOR_F fallback);
    void DrawGrid(ID2D1DeviceContext* dc);
    void DrawField(ID2D1DeviceContext* dc, const D2D1_RECT_F& r, float fontPx, bool big);
    void DrawAppIcon(ID2D1DeviceContext* dc, int app, const D2D1_RECT_F& r);
    std::vector<int> GridApps() const;
    int PageSize() const { return cols_ * rows_; }

    bool grid_ = false;
    std::wstring query_;
    std::vector<Result> results_;
    int sel_ = 0;
    int page_ = 0;
    float pageAnim_ = 0;
    int cols_ = 7, rows_ = 5;
    bool caretOn_ = true;
    glass::Cache cache_;

    // Installed apps and their icons, filled by a worker thread.
    std::mutex mu_;
    std::vector<InstalledApp> apps_, incoming_;
    std::vector<IconPixels> iconPx_, incomingIcons_;
    bool listArrived_ = false, iconsArrived_ = false;
    std::vector<ComPtr<ID2D1Bitmap1>> iconBmp_;
    uint64_t iconGen_ = 0;
    bool indexing_ = false, indexReady_ = false;
    int bitmapsThisFrame_ = 0;

    // Files found for the query (kept while the next search runs, filtered by what is typed).
    spot::FileSearch fileSearch_;
    std::vector<spot::FileHit> files_;
    std::vector<ComPtr<ID2D1Bitmap1>> fileBmp_;
    uint64_t fileGen_ = 0;
    std::wstring lastFileQuery_;

public:
    // Self-test: the result rows of a query in the search, as "kind:title" lines.
    std::vector<std::wstring> RowsForTest(const std::wstring& query);
};
