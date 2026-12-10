# Using TaskBar Media Control

[Back to the README](../README.md)

- [Controls](#controls)
- [Settings](#settings)
- [Updates](#updates)
- [Uninstall](#uninstall)
- [Reporting a problem](#reporting-a-problem)

## Controls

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
| `[Position]` `Position` | `Auto` | Which side of the taskbar icons the widget goes on. `Auto` sits left of centered icons and moves right of them when the left is full. `Left` or `Right` stays on that side, and hides while it has no room |
| `[Position]` `Offset` | `0` | Extra space (0 to 1000 pixels at 100% scaling) between the widget and the screen edge on the left side, or the icons on the right side. Use it to make room for other taskbar tools |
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
3. Delete the exe, and the `settings.ini` and `.log` file next to it. If you ran it from a read-only folder, also delete
   `%APPDATA%\TaskbarMedia`.

Nothing else is left behind.

## Reporting a problem

Each run writes a short diagnostic log to `TaskbarMedia.log` next to the exe,
replacing the previous one. When something goes wrong, open an
[issue](https://github.com/SaintMusa/TaskBar-Media-Control/issues) and attach
that file. It lists what the app saw: the taskbar layout, the apps and titles
that were playing, and update checks. Read it over before sharing, in case a
title is something you'd rather keep to yourself.
