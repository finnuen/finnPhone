#pragma once

#include <windows.h>

#include <string>

namespace fp {

// The newest published release, as a tag like "1.4". Empty when the check
// failed, which is the same answer as "no release exists yet" on purpose: a
// program that complains when GitHub is unreachable is worse than one that says
// nothing.
std::string FetchLatestReleaseTag();

// 1.10 is newer than 1.9; a leading v is ignored; missing parts count as zero.
bool VersionIsNewer(const std::string& candidate, const std::string& current);

// Asks in the background and posts WM_APP_UPDATE when the answer arrives.
// user_asked decides whether a failure or an "up to date" is worth a dialog.
void StartUpdateCheck(HWND hwnd, bool user_asked);

// Reads what the last check found. Valid once WM_APP_UPDATE has arrived.
void LastUpdateResult(std::string* tag, bool* failed, bool* was_asked);

}  // namespace fp
