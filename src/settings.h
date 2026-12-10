#pragma once
#include <windows.h>
#include <string>
#include <vector>

// Which side of the taskbar icons the widget goes on.
enum class WidgetPosition { Auto, Left, Right };

// User settings, kept in settings.ini next to TaskbarMedia.exe (or in
// %APPDATA%\TaskbarMedia when that folder isn't writable). The file is plain
// text with a comment on every setting, so it can be edited by hand; the app
// watches it and applies changes as soon as it's saved.
struct Settings {
    // Keep showing the last track while paused instead of hiding after a delay.
    bool stayVisibleWhenPaused = false;
    UINT hideAfterPausedSeconds = 30;
    // Color the seekbar with the cover art's main color.
    bool artColorSeekbar = true;
    // Ask GitHub for a newer release at start and once a day.
    bool checkForUpdates = true;

    // Auto: left of centered icons, or right of them when the left is full.
    // Left / Right: only that side; the widget hides while it has no room.
    WidgetPosition position = WidgetPosition::Auto;
    // Extra space, in DIPs, between the widget and the bar's edge (left side)
    // or the icons (right side), to make room for other taskbar tools.
    UINT offset = 0;

    // Apps never to show, matched exactly (ignoring case) against the app's
    // name ("Spotify"), exe ("msedge.exe") or AppUserModelID.
    std::vector<std::wstring> ignoredApps;
    // The app to show whenever it's open, over every other rule. Swapping to
    // another app still works and lasts until you swap back, that app closes,
    // or the pinned app starts playing.
    std::wstring pinnedApp;
    // While a music app is playing it wins over every other app.
    bool preferMusicApps = true;
    // What counts as a music app: matched against the app's name or ID.
    std::vector<std::wstring> musicApps;
    // Show a browser only while no other app is playing.
    bool preferNonBrowsers = false;
    // What counts as a browser: matched against the app's name or ID.
    std::vector<std::wstring> browsers;

    // Keys that work from any app, like "Ctrl+Alt+Up". Empty = off (the default).
    std::wstring hotkeyPlayPause;
    std::wstring hotkeyNext;
    std::wstring hotkeyPrevious;
    std::wstring hotkeySwitchApp;

    bool operator==(const Settings&) const = default;
};

// HideAfterPausedSeconds is kept between 1 second (0 would hide at once) and
// one day, whether it comes from the file or the settings window. The upper
// bound also keeps seconds * 1000 inside the 32-bit milliseconds SetTimer takes.
constexpr UINT kMinHideAfterPausedSeconds = 1;
constexpr UINT kMaxHideAfterPausedSeconds = 86400;
UINT ClampHideAfterPausedSeconds(unsigned long seconds);

// Offset is kept within a wide taskbar's width; "-1" in the file reads as
// 4294967295 and would push the widget off the screen.
constexpr UINT kMaxOffset = 1000;
UINT ClampOffset(unsigned long offset);

// "Auto", "Left" or "Right" in the file, in any case; anything else is Auto.
WidgetPosition ParsePosition(const std::wstring& text);
const wchar_t* PositionName(WidgetPosition position);

std::wstring SettingsPath();
// Creates the file with defaults and comments on first run.
Settings LoadSettings();
void SaveSettings(const Settings& settings);

// "Start with Windows" lives in the registry (HKCU Run), not the file.
bool StartsWithWindows();
void SetStartWithWindows(bool enabled);
