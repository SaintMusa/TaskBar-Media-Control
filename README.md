# TaskBar Media Control

**See and control whatever is playing, right on the Windows 11 taskbar.**

TaskBar Media Control puts a small player in the empty part of your taskbar:
cover art, title, artist, a seekbar, and previous / play-pause / next buttons.
Click it for a bigger pop-up player. It works with any app that reports its
media to Windows, such as Spotify, browsers (YouTube, Twitch) and media players.

It is one small `.exe` with no installer and no runtime to install. It uses no
CPU while nothing changes, and it doesn't modify Explorer or any system file.

> AI was used in making this project.

## Download

Get it from the
[latest release](https://github.com/SaintMusa/TaskBar-Media-Control/releases/latest):
`TaskbarMedia.exe` for most PCs, or `TaskbarMedia-arm64.exe` for ARM PCs such
as Snapdragon laptops. Put it in any folder and run it. There's nothing to
install. The widget appears on the taskbar as soon as an app plays something.

The first time you run it, Windows may say *Windows protected your PC*,
because the exe isn't code-signed (signed with a paid certificate). Click
**More info**, then **Run anyway**.

Requires Windows 11. The widget sits in the free space left of centered
taskbar icons, or right of the icons when they are left-aligned. You can pick
the side and add space to make room for other taskbar tools.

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
- Choose which side of the taskbar icons it sits on, and nudge it along
- Optional global hotkeys, off by default
- Optional start with Windows
- Tells you when a new version is out on GitHub (can be turned off)
- Follows the system light/dark theme
- Comes back by itself if Explorer restarts

## Documentation

- [Using TaskBar Media Control](docs/USAGE.md): controls, keys, settings,
  updates and uninstalling
- [Building and contributing](docs/BUILDING.md): building from source, how the
  code is organized, and making a release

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
