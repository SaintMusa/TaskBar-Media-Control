# TaskBar Media Control

**See and control whatever is playing, right on the Windows 11 taskbar.**

TaskBar Media Control puts a small player in the empty part of your taskbar:
cover art, title, artist, a seekbar, and previous / play-pause / next buttons.
Click it for a bigger pop-up player. It works with any app that reports its
media to Windows, such as Spotify, browsers (YouTube, Twitch) and media players.

It is one small `.exe` with no installer and no runtime to install. It uses no
CPU while nothing changes, and it doesn't modify Explorer or any system file.

> AI was used in making this project.

## Contents

- [Features](#features)
- [Requirements](#requirements)
- [Build](#build)
- [Use](#use)
- [Settings](#settings)
- [Updates](#updates)
- [Uninstall](#uninstall)
- [How it works](#how-it-works)
- [Known limitations](#known-limitations)
- [Credits](#credits)

## Features

**On the taskbar**

- Cover art with the playing app's icon on its corner
- Title and artist, dimmed while paused; long text scrolls back and forth
- Previous / play-pause / next buttons, greyed out when the app doesn't allow them
- A seekbar along the bottom edge in the cover art's color, hidden for live streams
- Cross-fade when the track changes
- Mouse wheel: scroll to switch apps, Shift + scroll to seek 5 seconds,
  Ctrl + scroll to change the playing app's own volume

**Pop-up player**

- Big cover art, a draggable seekbar, shuffle and repeat
- A list of every app with media, to switch between them
- Keyboard control while it's open

**Choosing which app to show**

- Music apps take priority over browsers and video players (can be turned off)
- Pin an app to keep it on the widget while others play
- Hide apps you never want to see, or show browsers only when nothing else plays

**Everything else**

- Hides itself when nothing is playing, or after a while paused (or stays, if you prefer)
- A settings window for every option, including picking hotkeys by pressing them
- Optional global hotkeys, off by default
- Optional start with Windows
- Tells you when a new version is out on GitHub (can be turned off)
- Follows the system light/dark theme
- Comes back by itself if Explorer restarts

## Requirements

- **Windows 11.** The widget sits in the free space left of centered taskbar
  icons, or right of the icons when they are left-aligned.
- **To build:** Visual Studio 2026 with the *Desktop development with C++*
  workload, which includes CMake, Ninja and the Windows SDK.

## Build

From a *Developer PowerShell for VS*, in the project folder:

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
```

```powershell
cmake --build build
```

This produces one file, `build\TaskbarMedia.exe`. The C++ runtime is linked
in, so it runs on any Windows 11 PC without the Visual C++ Redistributable.
Copy it to any folder you like and run it from there.

To run the tests:

```powershell
ctest --test-dir build --output-on-failure
```

## Use

Run `TaskbarMedia.exe`. The widget appears on the taskbar as soon as an app
plays something.

| To... | Do this |
|---|---|
| Play, pause, skip | Click the buttons |
| Open the pop-up player | Click anywhere else on the widget |
| Switch to another app with media | Scroll over the widget, or click **›** (one scroll gesture switches one app) |
| Seek | Shift + scroll |
| Change the app's volume | Ctrl + scroll |
| See the full title | Rest the mouse on the widget |
| Open shuffle, repeat, hiding apps, **Settings...**, **Check for updates** and **Exit** | Right-click the widget |

In the pop-up player, click the art or the app name to bring that app forward.
Esc or a click elsewhere closes the pop-up. While it's open:

| Key | Action |
|---|---|
| Space | Play or pause |
| ← / → | Previous / next track |
| Shift + ← / → | Seek |
| ↑ / ↓ | Move through the app list |
| Enter | Switch to the selected app |

## Settings

Open the settings window from the pop-up's gear button or with right-click >
**Settings...**. It saves each change as you make it.

The settings live in `settings.ini` next to `TaskbarMedia.exe` (right-click >
**Open settings file**), so you can also edit them by hand. Every setting in the
file has a comment, and changes apply as soon as you save. If the exe's folder
can't be written to, for example under Program Files, the file goes to
`%APPDATA%\TaskbarMedia\settings.ini` instead.

| Setting | Default | What it does |
|---|---|---|
| `StayVisibleWhenPaused` | `0` | `1` keeps showing the last track while paused |
| `HideAfterPausedSeconds` | `30` | Otherwise, hide after this many seconds paused (1 to 86400) |
| `ArtColorSeekbar` | `1` | Color the seekbar with the cover art's main color |
| `CheckForUpdates` | `1` | Ask GitHub for a newer version 10 seconds after start and once a day |
| `Ignore` | empty | Apps never to show, separated by `;`. Use the name from the right-click menu (`Spotify`), an exe name (`msedge.exe`) or an app ID |
| `Pinned` | empty | An app to show whenever it's open. Switching away lasts until you switch back or the pinned app plays |
| `PreferMusicApps` | `1` | While a music app plays, show it over any other app |
| `MusicApps` | Spotify, Apple Music, TIDAL, foobar2000 and others | What counts as a music app |
| `PreferNonBrowsers` | `0` | Show a browser only while no other app plays |
| `Browsers` | Chrome, Edge, Firefox, Brave and others | What counts as a browser |
| `[Hotkeys]` `PlayPause`, `Next`, `Previous`, `SwitchApp` | empty (off) | Keys that work from any app |

A hotkey is any of Ctrl, Alt, Shift and Win plus one key, joined with `+`, for
example `PlayPause=Ctrl+Alt+Up`. The key can be a letter, a digit, F1 to F24,
Space, an arrow (Left, Right, Up, Down), Home, End, PageUp or PageDown. In the
settings window you can press the keys instead of typing them.

## Updates

TaskbarMedia asks GitHub for the project's latest release 10 seconds after it
starts and once a day after that. When a newer version is out, it shows what
changed and offers to open the download page; the menu keeps an
**Update available** item until you update. It doesn't download or install
anything itself: you replace `TaskbarMedia.exe` with the new one. Your
settings stay, since they're in `settings.ini`.

The check sends one HTTPS request to `api.github.com`, which sees your IP
address like any website you visit. Nothing else is sent. To turn it off, clear
**Check for updates** in the settings window or set `CheckForUpdates=0`. You
can still check by hand from the right-click menu or the settings window.

## Uninstall

1. If you turned on **Start with Windows**, turn it off first. This removes the
   `TaskbarMedia` entry under
   `HKEY_CURRENT_USER\Software\Microsoft\Windows\CurrentVersion\Run`.
2. Right-click the widget and choose **Exit TaskbarMedia**.
3. Delete `TaskbarMedia.exe`, and the `settings.ini` and `TaskbarMedia.log`
   next to it. If you ran it from a read-only folder, also delete
   `%APPDATA%\TaskbarMedia`.

Nothing else is left behind.

## How it works

The widget is an ordinary child window of the taskbar (`Shell_TrayWnd`).
Nothing is injected into Explorer and no system files are changed.

The app is event-driven: it wakes up only when Windows reports a change. The
only repeating timers are the seekbar, which redraws once each time the bar
grows by a pixel, and scrolling text, which only copies a pre-drawn strip of
pixels while the text moves. Both run only while something plays and the
widget is visible, so an idle widget uses no CPU. The one exception is the
once-a-day update check, which can be turned off.

| File | What it does |
|---|---|
| `src/main.cpp` | The widget window: layout, drawing (Direct2D in software mode), menu and tooltip. A hidden window listens for Windows broadcasts such as Explorer restarts and theme changes. |
| `src/popup.*` | The pop-up player: its own window with Windows 11 acrylic, created on open and destroyed on close. |
| `src/settings_window.*` | The settings window: three pages drawn with Direct2D, with Windows' own text boxes for typing. It saves through the same `settings.*` code as the menu. |
| `src/taskbar_watcher.*` | Finds the Start and Widgets buttons, the icon strip and the system tray with UI Automation, on its own thread, to learn where the free space is. |
| `src/placement.*` | Decides which side of the icons the widget goes on and how wide it is, from plain numbers, so `tests/` can check it. |
| `src/media_watcher.*` | Follows the Windows media sessions (`GlobalSystemMediaTransportControls`) on one worker thread, and decodes cover art and app icons. |
| `src/app_filter.*` | The rules for which app to show, kept free of Windows objects so `tests/` can check them. |
| `src/app_info.*` | The app behind a media session: its name, exe and windows (to bring it forward). |
| `src/settings.*` | Reading and writing `settings.ini`, and the Start with Windows entry. |
| `src/hotkey.*` | Reading and writing hotkeys such as `Ctrl+Alt+Up`, for the settings file and the window's key capture. |
| `src/list_text.*` | The `;`-separated lists in `settings.ini`. |
| `src/volume.*` | Changing one app's volume through the Windows audio session API. |
| `src/updater.*` | The update check: asks GitHub's API for the latest release with WinHTTP, on a thread of its own, and reads the JSON reply. |
| `src/version_compare.*` | Reading and comparing version numbers such as `v1.10.0`, part by part as numbers, so `tests/` can check them. |
| `src/version.h.in`, `src/version.rc` | The version, set once in `CMakeLists.txt` (`project(... VERSION ...)`). CMake fills it into `version.h`, which the update check and `version.rc` both read. `version.rc` is the name and version Windows shows for the exe, in Task Manager and the Startup apps list. |

Each run writes a short diagnostic log to `TaskbarMedia.log` next to the exe,
replacing the previous one. It helps when reporting a problem.

## Known limitations

- Only the main monitor's taskbar is used.
- The widget needs 160 px of free taskbar. It hides when open apps fill that
  space, and returns when there is room again.
- With left-aligned icons, it shrinks to stop short of other apps' taskbar
  windows (for example TrafficMonitor) rather than covering them.
- Browsers report one media session for the whole browser, so with several
  tabs playing, only the one the browser picks is shown.
- Some apps don't report a playback position, so they get no seekbar.

## Credits

These open-source projects were studied for ideas. No code was copied from them.

- [TrafficMonitor](https://github.com/zhongyang219/TrafficMonitor): attaching a window to the taskbar
- [Deskband11Lib](https://github.com/airtaxi/Deskband11Lib): finding free taskbar space with UI Automation
- [minibar](https://github.com/AceisX/minibar-now-playing-overlay): lightweight media session handling and drawing
- [Taskbar Fluent Media Player](https://github.com/Salyts/Taskbar-Fluent-Media-Player): the original inspiration
