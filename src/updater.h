// Software updates. MacClone asks GitHub for the newest release, reads the update manifest (a small
// JSON block that CI embeds in the release notes: version, installer, size, SHA-256), downloads
// MacCloneSetup.exe to %LOCALAPPDATA%\MacClone\Updates, checks its size and SHA-256, and runs it
// with --update. The installer closes MacClone, puts the new MacClone.exe in place (keeping the
// "start with Windows" and desktop shortcut choices), starts it again and leaves a note that the
// new MacClone reads once to say how it went.
//
// Everything runs on one worker thread at a time; the shell window gets WM_MC_UPDATE when the
// phase changes or the download moves on. Between checks nothing runs at all.
#pragma once
#include "common.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

namespace update {

struct Release {
    std::wstring version; // e.g. 0.0.0.5
    std::wstring url;     // the installer's address (or, with a test feed, a local file)
    std::wstring sha256;  // 64 lowercase hex digits
    uint64_t size = 0;    // bytes, 0 when the feed doesn't say
    std::wstring notes;   // what's new, as plain text ("• " starts a bullet)
    std::wstring page;    // the release page on GitHub
};

enum class Phase {
    Idle,        // nothing to show
    Checking,    // asking the feed
    UpToDate,    // this is the newest version
    Available,   // a newer version is waiting for the user's go
    Downloading, // fetching the installer
    Verifying,   // checking its size and SHA-256
    Ready,       // downloaded and checked; Install() runs it
    Installing,  // the installer is running; it closes and restarts MacClone
    Failed,      // see error
};

struct Status {
    Phase phase = Phase::Idle;
    bool manual = false;   // the user asked for this check (so "up to date" and errors show)
    bool checkFailed = false; // the failure happened while checking, not while updating
    Release rel;
    uint64_t done = 0, total = 0; // download progress in bytes
    double bytesPerSec = 0;
    std::wstring error;
    std::wstring file;     // the verified installer (Ready, Installing)
    double changedAt = 0;  // mc::Now() of the last phase change
};

// The running version (MACCLONE_VERSION).
std::wstring Current();
// Compares dotted versions ("v0.0.0.10" > "0.0.0.9"): <0, 0 or >0.
int Compare(const std::wstring& a, const std::wstring& b);
// The feed: [Update] Feed in MacClone.ini or MACCLONE_UPDATE_FEED (a URL or a local JSON file,
// for testing), else GitHub's newest release of hamadddds1/MacClone.
std::wstring FeedUrl();
bool CustomFeed();
// [Update] Feed from the settings (empty: GitHub).
void SetFeedOverride(const std::wstring& feed);
// Reads a feed: GitHub's release JSON (with the embedded manifest, or the asset's own SHA-256
// digest for releases made before the manifest existed), or a plain manifest
// {"version","url","size","sha256","notes"}. official: only installers from MacClone's own GitHub
// releases are accepted.
bool ParseFeed(const std::string& json, bool official, Release& out, std::wstring& error);
// Release notes (Markdown) as plain text for the update card.
std::wstring CleanNotes(const std::wstring& markdown);
// SHA-256 of a file as 64 lowercase hex digits ("" if it can't be read).
std::wstring Sha256OfFile(const std::wstring& path);
// %LOCALAPPDATA%\MacClone\Updates (created on use).
std::wstring UpdatesDir();

class Updater {
public:
    static Updater& Get();
    // The window that gets WM_MC_UPDATE.
    void SetWindow(HWND h) { hwnd_ = h; }
    // Looks for a newer version on a worker thread. manual: the user asked.
    void Check(bool manual);
    // Downloads and verifies the release found by Check (Available -> Downloading -> Verifying -> Ready).
    void Download();
    // Stops a check or download (the phase goes back to Available or Idle).
    void Cancel();
    // Runs the verified installer with --update. MacClone is then closed and restarted by it.
    bool Install();
    // Back to Idle (the card was closed); the release found is kept for Settings.
    void Dismiss();
    Status State() const;
    // Ends any worker (at quit). Blocks for at most a moment: a running request is aborted.
    void Stop();
    // For the self-test: the same download and check as Download(), run on this thread.
    bool DownloadNow(const Release& r, std::wstring& file, std::wstring& error);

private:
    Updater() = default;
    void Set(Phase p, const std::wstring& error = L"");
    void Join();
    bool Fetch(const Release& r, std::wstring& file, std::wstring& error);
    HWND hwnd_ = nullptr;
    mutable std::mutex mu_;
    Status st_;
    std::thread worker_;
    std::atomic<bool> cancel_{false};
    mutable std::atomic<bool> posted_{false};
};

// The note the installer leaves after an update, read (and removed) once by the new MacClone.
struct Outcome {
    bool found = false, ok = false;
    std::wstring version, error;
    std::wstring notes; // what's new in the version installed
};
Outcome TakeOutcome();
// Deletes old downloads (keeps nothing older than this run's).
void CleanUp();

} // namespace update
