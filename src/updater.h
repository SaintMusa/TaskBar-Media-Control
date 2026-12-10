#pragma once
#include <windows.h>
#include <string>

// Asks GitHub for the newest release of TaskbarMedia, on a thread of its own
// so a slow network never holds up the widget. Like TrafficMonitor, it only
// tells the user: installing the new version is left to them.

// This copy's version, from CMakeLists.txt.
const wchar_t* CurrentVersion();

struct UpdateResult {
    enum class Status {
        UpToDate,  // the latest release is this version or older
        Available, // a newer release exists
        NoRelease, // the repository has no release yet
        Failed,    // no answer, or one that couldn't be read
    };
    Status status = Status::Failed;
    std::wstring version; // the latest release's tag, such as "v1.1.0"
    std::wstring pageUrl; // its page on GitHub, always under the project's URL
    std::wstring notes;   // what the release says changed, as written on GitHub
    std::wstring error;   // for Failed: what went wrong, for the log and the user
};

// Starts a check. When it ends, the result is posted to `window` as `message`,
// with an UpdateResult* in lParam that the receiver must delete.
void StartUpdateCheck(HWND window, UINT message);

// The project's releases page, for when a release has no page of its own.
const wchar_t* ReleasesPageUrl();
