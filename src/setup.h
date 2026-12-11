// MacClone's own installer and uninstaller.
//
// MacCloneSetup.exe is MacClone.exe with the app itself embedded as a resource ("PAYLOAD").
// It installs per user, without admin rights, into %LOCALAPPDATA%\Programs\MacClone, and writes
// every file, folder, shortcut and registry entry it creates into install-manifest.txt.
//
// The uninstaller is the installed MacClone.exe started with --uninstall. It copies itself to
// %TEMP% (so the app's own file is free to delete), runs from there with --uninstall-run, puts
// Windows back (taskbar, notification banners, minimize animation), removes everything in the
// manifest plus MacClone's data folders and registry keys, checks that nothing is left, shows
// the list, and finally deletes its own temporary copy.
//
// Command lines (all also work without a window: add --quiet, and --report <file> for a log):
//   MacCloneSetup.exe [--quiet] [--no-autostart] [--desktop] [--launch]
//   MacClone.exe --uninstall [--quiet] [--report <file>]
//   MacCloneSetup.exe --shots <dir>     screenshots of every installer and uninstaller page (tests;
//                                       nothing is installed or removed)
#pragma once
#include "common.h"

namespace setup {

// True when this exe carries the app to install (it is MacCloneSetup.exe).
bool HasPayload();

int RunInstaller(const std::wstring& cmd);
int StartUninstall(const std::wstring& cmd);
int RunUninstaller(const std::wstring& cmd);

// Ends a running MacClone (watchdog and shell) and waits up to 5 seconds.
void EndRunningMacClone();

} // namespace setup
