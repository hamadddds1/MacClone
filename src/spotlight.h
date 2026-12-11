// What the Spotlight search finds besides apps: files in the user's own folders, Windows settings
// pages and system commands, and unit conversions. The launcher's search mode shows them.
#pragma once
#include "common.h"

#include <atomic>
#include <memory>
#include <mutex>

namespace spot {

// "10 km", "5 kg to lb", "30 c in f", "60 mph" → the value in the other unit ("6.21 mi").
bool Convert(const std::wstring& query, std::wstring& out);

// A Windows settings page, a MacClone settings page or a command, matched by name and keywords.
struct Place {
    std::wstring title, sub;
    std::wstring target; // "ms-settings:…", "macclone:<page>", "cmd:<name>" or a program
    int glyph = 0;       // kGear, kPower, kLock, kMoon, kTrash, kWindows
    int score = 0;
};
enum Glyph { kGear, kPower, kLock, kMoon, kTrash, kWindows };
std::vector<Place> Places(const std::wstring& query, size_t max);

// A file or folder whose name matches.
struct FileHit {
    std::wstring name, path, folder; // folder: where it is, for the second line
    bool dir = false;
    int score = 0;
    IconPixels icon;
};
// Scores a name against a query (both lower case): 0 when it does not match.
int NameScore(const std::wstring& lowerName, const std::wstring& q);

// Looks through Recent items, the Desktop, Downloads, Documents, Pictures, Videos and Music on a
// background thread (a few hundred milliseconds at most, nothing kept between searches) and posts
// `msg` to `notify` when it has the best matches. A newer search cancels the older one.
class FileSearch {
public:
    void Start(const std::wstring& lowerQuery, HWND notify, UINT msg);
    void Cancel();
    // The results of the newest search, once it finished (empty before).
    bool Take(std::vector<FileHit>& out, std::wstring* forQuery = nullptr);

    // Self-test: search these folders instead of the user's own, and wait for the result.
    std::vector<FileHit> RunForTest(const std::vector<std::wstring>& roots, const std::wstring& lowerQuery);

private:
    struct Job {
        std::wstring q;
        std::atomic<bool> cancel{false};
    };
    struct Shared {
        std::mutex mu;
        std::shared_ptr<Job> current;
        std::vector<FileHit> done;
        std::wstring doneFor;
        bool ready = false;
    };
    std::shared_ptr<Shared> s_ = std::make_shared<Shared>();
};

std::vector<FileHit> SearchFolders(const std::vector<std::wstring>& roots, const std::wstring& q, const std::atomic<bool>* cancel,
                                   size_t max);
std::vector<std::wstring> DefaultRoots();

} // namespace spot
