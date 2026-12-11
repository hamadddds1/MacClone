// Clipboard history: everything copied while MacClone runs (text, pictures, files), in a search
// panel on Win+Alt+V. Enter or a click pastes the item into the app you were in; right-click to
// pin, copy or delete. Kept only in memory, never written to disk, and items that password
// managers mark as private are never kept.
#pragma once
#include "imm.h"
#include "menu.h"

namespace clip {
struct Item {
    enum Kind { Text, Image, Files } kind = Text;
    std::wstring text;          // the text, or the files' paths one per line
    std::vector<uint8_t> png;   // a picture, kept as PNG (far smaller than pixels)
    IconPixels thumb;           // a small copy of the picture for the list
    int w = 0, h = 0;           // the picture's own size
    uint64_t hash = 0;          // to spot the same thing copied again
    double at = 0;              // when it was copied (mc::Now)
    bool pinned = false;
    // One line for the list: whitespace folded, cut to a sensible length.
    std::wstring Line() const;
};

// The list itself, newest first. Pinned items stay when the list is cleared or full.
class History {
public:
    static constexpr size_t kMax = 60;      // items kept (pinned ones don't count)
    static constexpr size_t kMaxImages = 12;
    // Adds an item; the same thing copied again moves to the top instead.
    void Add(Item it);
    void Remove(size_t i);
    void TogglePin(size_t i);
    void Clear(); // keeps pinned items
    const std::vector<Item>& Items() const { return items_; }
    // Items matching every word of the query (case-insensitive), in list order.
    std::vector<size_t> Filter(const std::wstring& query) const;

private:
    std::vector<Item> items_;
};

uint64_t Hash(const void* p, size_t n, uint64_t seed = 1469598103934665603ull);
// True when the app that copied asked clipboard history to leave it alone (password managers).
bool IsPrivate();
// Reads what's on the clipboard now; false when there's nothing to keep.
bool Read(HWND owner, Item& out);
// Puts an item back on the clipboard.
bool Write(HWND owner, const Item& it);
// "now", "5m", "2h", "3d".
std::wstring Age(double seconds);
bool EncodePng(const IconPixels& px, std::vector<uint8_t>& out);
bool DecodePng(const std::vector<uint8_t>& png, IconPixels& out);
IconPixels Shrink(const IconPixels& px, int maxSide);
} // namespace clip

class ClipPanel : public ImmSurface {
public:
    bool Create();
    void Open();
    void Close();
    bool IsOpen() const { return Visible() && !Closing(); }
    clip::History& History() { return history_; }
    // A new clipboard change (App forwards WM_CLIPBOARDUPDATE).
    void OnClipboard();
    // Pastes item `i` of the current list into the app that was in front (test: no keys sent).
    void Paste(size_t i, bool sendKeys = true);
    const std::vector<size_t>& ShownForTest() const { return shown_; }
    void SetQueryForTest(const std::wstring& q) {
        query_ = q;
        Refilter();
    }

protected:
    void DrawUI(ID2D1DeviceContext* dc) override;
    void OnClick(int id) override;
    void OnRightClick(int id) override;
    void OnHover(int id) override;
    bool OnKey(WPARAM vk) override;
    void OnChar(wchar_t c) override;
    void OnWheel(float notches) override;
    void OnDeactivated() override {
        if (!menu_.IsOpen()) Close();
    }
    void DropCaches() override;
    LRESULT HandleMore(UINT m, WPARAM w, LPARAM l) override;

private:
    void Layout();
    void Refilter();
    void Ensure(); // keeps the selection in view
    std::wstring query_;
    std::vector<size_t> shown_; // indexes into the history
    int sel_ = 0, top_ = 0;
    bool caretOn_ = true;
    HWND prev_ = nullptr; // the app to paste into
    clip::History history_;
    glass::Cache cache_;
    std::map<uint64_t, ComPtr<ID2D1Bitmap1>> thumbs_; // pictures by item hash
    uint64_t thumbGen_ = 0;
    MenuPopup menu_;
    bool menuMade_ = false;
    bool writing_ = false; // our own clipboard write
};
